#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/PauseLayer.hpp>
#include <Geode/utils/async.hpp>
#include <Geode/utils/file.hpp>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <iomanip>
#include <string>
#include <sstream>
#include <initializer_list>
#include <string_view>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr int START_POS_OBJECT_ID = 31;
    constexpr float LEGACY_END_WALL_PADDING = 355.f;
    constexpr float GAME_TICKS_PER_SECOND = 240.f;

    constexpr float ANALYSIS_WINDOW = 600.f;
    constexpr float ANALYSIS_STEP = 300.f;
    constexpr float CHALLENGE_LEAD_IN = 150.f;
    constexpr float MIN_SUGGESTION_SPACING = 700.f;
    constexpr float EXISTING_STARTPOS_TOLERANCE = 40.f;
    constexpr size_t MAX_DIFFICULTY_POSITIONS = 8;

    struct LevelExtent {
        float rightmostObjectX = 0.f;
        float oldEstimatedHalfwayX = 0.f;
    };

    struct AnalysisObject {
        float x = 0.f;
        GameObjectType type = GameObjectType::Decoration;
    };

    struct TrajectorySample {
        float x = 0.f;
        float y = 0.f;
    };

    // Samples are scoped to the editor instance that imported them, so a macro
    // from one level is never silently reused for another level.
    std::vector<TrajectorySample> g_macroTrajectory;
    int g_macroLevelID = 0;
    std::string g_macroLevelName;

    bool g_isRecording = false;
    int g_recordingLevelID = 0;
    std::string g_recordingLevelName;
    std::vector<TrajectorySample> g_recordedTrajectory;
    std::string g_lastSavedMacroPath;
    std::string g_lastSaveError;

    struct WindowScore {
        float startX = 0.f;
        float score = 0.f;
        float firstHazardX = -1.f;
    };

    LevelExtent getLevelExtent(LevelEditorLayer* editor) {
        LevelExtent extent;
        if (!editor || !editor->m_objects) return extent;

        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) continue;
            extent.rightmostObjectX = std::max(extent.rightmostObjectX, object->getPositionX());
        }

        extent.oldEstimatedHalfwayX = extent.rightmostObjectX * 0.5f;
        return extent;
    }

    CCPoint getGameplayPositionAtX(LevelEditorLayer* editor, float x);

    CCPoint getPositionForProgress(LevelEditorLayer* editor, float progress, const LevelExtent& extent) {
        if (!editor || !editor->m_level) return { -1.f, 0.f };
        progress = std::clamp(progress, 0.f, 1.f);

        const int verifiedTicks = editor->m_level->m_timestamp;
        if (verifiedTicks > 0) {
            const float time = static_cast<float>(verifiedTicks) * progress / GAME_TICKS_PER_SECOND;
            const CCPoint timelinePosition = editor->posForTime(time);
            if (std::isfinite(timelinePosition.x) && timelinePosition.x > 0.f) {
                return getGameplayPositionAtX(editor, timelinePosition.x);
            }
        }

        float x = -1.f;
        if (std::isfinite(editor->m_levelLength) && editor->m_levelLength > 0.f) {
            x = editor->m_levelLength * progress;
        } else if (extent.rightmostObjectX > 0.f) {
            x = (extent.rightmostObjectX + LEGACY_END_WALL_PADDING) * progress;
        }

        return x > 0.f ? getGameplayPositionAtX(editor, x) : CCPoint{ -1.f, 0.f };
    }

    bool isHazard(GameObjectType type) {
        return type == GameObjectType::Hazard || type == GameObjectType::AnimatedHazard;
    }

    bool isInteractive(GameObjectType type) {
        switch (type) {
            case GameObjectType::YellowJumpPad:
            case GameObjectType::PinkJumpPad:
            case GameObjectType::RedJumpPad:
            case GameObjectType::GravityPad:
            case GameObjectType::SpiderPad:
            case GameObjectType::YellowJumpRing:
            case GameObjectType::GravityRing:
            case GameObjectType::PinkJumpRing:
            case GameObjectType::RedJumpRing:
            case GameObjectType::GreenRing:
            case GameObjectType::DropRing:
            case GameObjectType::DashRing:
            case GameObjectType::GravityDashRing:
            case GameObjectType::SpiderOrb:
            case GameObjectType::TeleportOrb:
            case GameObjectType::CustomRing:
                return true;
            default:
                return false;
        }
    }

    bool isTransition(GameObjectType type) {
        switch (type) {
            case GameObjectType::InverseGravityPortal:
            case GameObjectType::NormalGravityPortal:
            case GameObjectType::ShipPortal:
            case GameObjectType::CubePortal:
            case GameObjectType::BallPortal:
            case GameObjectType::UfoPortal:
            case GameObjectType::WavePortal:
            case GameObjectType::RobotPortal:
            case GameObjectType::SpiderPortal:
            case GameObjectType::SwingPortal:
            case GameObjectType::RegularSizePortal:
            case GameObjectType::MiniSizePortal:
            case GameObjectType::DualPortal:
            case GameObjectType::SoloPortal:
            case GameObjectType::TeleportPortal:
            case GameObjectType::InverseMirrorPortal:
            case GameObjectType::NormalMirrorPortal:
            case GameObjectType::GravityTogglePortal:
                return true;
            default:
                return false;
        }
    }

    std::vector<AnalysisObject> collectAnalysisObjects(LevelEditorLayer* editor, float endX) {
        std::vector<AnalysisObject> objects;
        if (!editor || !editor->m_objects) return objects;

        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) continue;
            const float x = object->getPositionX();
            if (!std::isfinite(x) || x < 0.f || x > endX) continue;

            // Ignore ordinary decoration and solid blocks for the first pass:
            // their visual density is not a reliable measure of gameplay difficulty.
            const auto type = object->m_objectType;
            if (isHazard(type) || isInteractive(type) || isTransition(type)) {
                objects.push_back({ x, type });
            }
        }

        std::sort(objects.begin(), objects.end(), [](const auto& a, const auto& b) {
            return a.x < b.x;
        });
        return objects;
    }

    std::vector<float> findDifficultyStarts(LevelEditorLayer* editor, float endX) {
        std::vector<float> suggestions;
        const auto objects = collectAnalysisObjects(editor, endX);
        if (objects.empty() || endX <= ANALYSIS_WINDOW) return suggestions;

        std::vector<WindowScore> scores;
        for (float start = 0.f; start + ANALYSIS_WINDOW <= endX; start += ANALYSIS_STEP) {
            const float finish = start + ANALYSIS_WINDOW;
            int hazards = 0;
            int interactions = 0;
            int transitions = 0;
            int closeHazardPairs = 0;
            float firstHazard = -1.f;
            float previousHazard = -1.f;

            for (const auto& object : objects) {
                if (object.x < start) continue;
                if (object.x >= finish) break;

                if (isHazard(object.type)) {
                    ++hazards;
                    if (firstHazard < 0.f) firstHazard = object.x;
                    if (previousHazard >= 0.f && object.x - previousHazard <= 110.f) {
                        ++closeHazardPairs;
                    }
                    previousHazard = object.x;
                }
                if (isInteractive(object.type)) ++interactions;
                if (isTransition(object.type)) ++transitions;
            }

            if (hazards == 0 && interactions == 0 && transitions == 0) continue;

            // Geometry-only heuristic, normalized and capped so a single
            // extremely dense cluster cannot dominate every other section.
            const float hazardScore = std::min(hazards / 7.f, 1.f);
            const float precisionScore = std::min(closeHazardPairs / 3.f, 1.f);
            const float interactionScore = std::min(interactions / 5.f, 1.f);
            const float transitionScore = std::min(transitions / 3.f, 1.f);
            const float total =
                0.45f * hazardScore +
                0.25f * precisionScore +
                0.15f * interactionScore +
                0.15f * transitionScore;

            scores.push_back({ start, total, firstHazard });
        }

        // Keep local peaks, rather than every overlapping window.
        std::vector<WindowScore> peaks;
        for (size_t i = 0; i < scores.size(); ++i) {
            const float before = i > 0 ? scores[i - 1].score : -1.f;
            const float after = i + 1 < scores.size() ? scores[i + 1].score : -1.f;
            if (scores[i].score >= 0.28f &&
                scores[i].score >= before &&
                scores[i].score >= after) {
                peaks.push_back(scores[i]);
            }
        }

        std::sort(peaks.begin(), peaks.end(), [](const auto& a, const auto& b) {
            return a.score > b.score;
        });

        for (const auto& peak : peaks) {
            if (peak.firstHazardX < 0.f) continue;
            const float candidate = std::max(0.f, peak.firstHazardX - CHALLENGE_LEAD_IN);

            bool tooClose = false;
            for (float chosen : suggestions) {
                if (std::abs(chosen - candidate) < MIN_SUGGESTION_SPACING) {
                    tooClose = true;
                    break;
                }
            }
            if (tooClose) continue;

            suggestions.push_back(candidate);
            if (suggestions.size() >= MAX_DIFFICULTY_POSITIONS) break;
        }

        std::sort(suggestions.begin(), suggestions.end());
        return suggestions;
    }

    bool hasStartPositionNear(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_objects) return false;
        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (object && object->m_objectID == START_POS_OBJECT_ID &&
                std::abs(object->getPositionX() - x) <= EXISTING_STARTPOS_TOLERANCE) {
                return true;
            }
        }
        return false;
    }



    bool getMacroNumber(
        const matjson::Value& record,
        std::initializer_list<std::string_view> keys,
        float& output
    ) {
        for (const auto key : keys) {
            auto number = record.get<float>(key);
            if (number && std::isfinite(number.unwrap())) {
                output = number.unwrap();
                return true;
            }
        }

        // Bots commonly store extra position data in a nested extension or
        // player object. Accept the common wrappers without assuming one bot.
        for (const auto* nestedKey : {
            "extensions", "extension", "position", "pos",
            "player", "player1", "p1"
        }) {
            const auto& nested = record[nestedKey];
            if (!nested.isObject()) continue;

            for (const auto key : keys) {
                auto number = nested.get<float>(key);
                if (number && std::isfinite(number.unwrap())) {
                    output = number.unwrap();
                    return true;
                }
            }
        }

        return false;
    }

    void collectMacroSamples(
        const matjson::Value& records,
        LevelEditorLayer* editor,
        float framerate,
        std::vector<TrajectorySample>& samples
    ) {
        auto array = records.asArray();
        if (!array) return;

        for (const auto& record : array.unwrap()) {
            if (!record.isObject()) continue;

            float y = 0.f;
            if (!getMacroNumber(
                record,
                { "ypos", "y", "playerY", "player1Y", "p1y" },
                y
            )) {
                continue;
            }

            float x = 0.f;
            if (!getMacroNumber(
                record,
                { "xpos", "x", "playerX", "player1X", "p1x" },
                x
            )) {
                // Standard GDR inputs are frame-based. Convert a frame to the
                // editor's timeline X when the macro only records a frame.
                float frame = 0.f;
                if (!getMacroNumber(record, { "frame", "f" }, frame) ||
                    !editor || framerate <= 0.f) {
                    continue;
                }

                const CCPoint timelinePosition = editor->posForTime(frame / framerate);
                x = timelinePosition.x;
            }

            if (std::isfinite(x) && std::isfinite(y) && x >= 0.f) {
                samples.push_back({ x, y });
            }
        }
    }

    bool getMacroYAtX(LevelEditorLayer* editor, float x, float& y) {
        if (!editor || !editor->m_level || g_macroTrajectory.size() < 2) return false;
        if (editor->m_level->m_levelID != g_macroLevelID ||
            editor->m_level->m_levelName != g_macroLevelName) return false;

        const auto upper = std::lower_bound(
            g_macroTrajectory.begin(),
            g_macroTrajectory.end(),
            x,
            [](const TrajectorySample& sample, float targetX) {
                return sample.x < targetX;
            }
        );

        constexpr float MAX_EXTRAPOLATION = 180.f;
        constexpr float MAX_INTERPOLATION_GAP = 600.f;

        if (upper == g_macroTrajectory.begin()) {
            if (std::abs(upper->x - x) > MAX_EXTRAPOLATION) return false;
            y = upper->y;
            return true;
        }

        if (upper == g_macroTrajectory.end()) {
            const auto& last = g_macroTrajectory.back();
            if (std::abs(last.x - x) > MAX_EXTRAPOLATION) return false;
            y = last.y;
            return true;
        }

        const auto& after = *upper;
        const auto& before = *(upper - 1);
        const float gap = after.x - before.x;
        if (gap <= 0.f || gap > MAX_INTERPOLATION_GAP) return false;

        const float t = std::clamp((x - before.x) / gap, 0.f, 1.f);
        y = before.y + (after.y - before.y) * t;
        return std::isfinite(y);
    }

    void importMacroPath(LevelEditorLayer* editor) {
        if (!editor) return;

        geode::utils::file::FilePickOptions options;
        options.filters.push_back({ "Position JSON / GDR JSON macro (*.json)", { ".json" } });

        Ref<LevelEditorLayer> editorRef(editor);
        geode::async::spawn(
            geode::utils::file::pick(
                geode::utils::file::PickMode::OpenFile,
                std::move(options)
            ),
            [editorRef](auto result) mutable {
                if (!result) {
                    FLAlertLayer::create(
                        "Macro Import",
                        "The file picker could not open a macro.",
                        "OK"
                    )->show();
                    return;
                }

                auto selectedPath = result.unwrap();
                if (!selectedPath) return;

                auto jsonResult = geode::utils::file::readJson(*selectedPath);
                if (!jsonResult) {
                    FLAlertLayer::create(
                        "Macro Import",
                        "Couldn't read that file as JSON. Select a GDR JSON macro file (.gdr.json).",
                        "OK"
                    )->show();
                    return;
                }

                const auto& root = jsonResult.unwrap();
                if (!root.isObject() || !editorRef) {
                    FLAlertLayer::create(
                        "Macro Import",
                        "That file does not look like a supported macro.",
                        "OK"
                    )->show();
                    return;
                }

                float framerate = 240.f;
                auto parsedFramerate = root.template get<float>("framerate");
                if (parsedFramerate && parsedFramerate.unwrap() > 0.f) {
                    framerate = parsedFramerate.unwrap();
                }

                std::vector<TrajectorySample> samples;

                // Position-aware bots may store a dense path separately.
                // ToastyReplay GDR JSON stores CBS playback anchors under "anchors";
                // each anchor has player 1 state in p1.x / p1.y. getMacroNumber
                // already checks the p1 wrapper, so these become path samples too.
                for (const auto* key : {
                    "positions", "playerPositions", "player1Positions",
                    "trajectory", "path", "anchors", "corrections"
                }) {
                    collectMacroSamples(root[key], editorRef, framerate, samples);
                }

                // Also accept per-input position extensions. If the bot only
                // saved button/frame inputs, this array will contain no Y data.
                collectMacroSamples(root["inputs"], editorRef, framerate, samples);

                std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
                    return a.x < b.x;
                });

                // Merge duplicate X samples (for example press and release on
                // the same frame) so interpolation has strictly increasing X.
                std::vector<TrajectorySample> merged;
                for (const auto& sample : samples) {
                    if (!merged.empty() && std::abs(merged.back().x - sample.x) < 0.01f) {
                        merged.back().y = (merged.back().y + sample.y) * 0.5f;
                    } else {
                        merged.push_back(sample);
                    }
                }

                if (merged.size() < 2) {
                    g_macroTrajectory.clear();
                    FLAlertLayer::create(
                        "Macro Has No Usable Y Path",
                        "This file doesn't contain at least two distinct player X/Y positions. Input-only replay macros cannot provide the player's path unless they include position extensions.",
                        "OK"
                    )->show();
                    return;
                }

                g_macroTrajectory = std::move(merged);
                g_macroLevelID = editorRef->m_level->m_levelID;
                g_macroLevelName = editorRef->m_level->m_levelName;
                log::info(
                    "StartPos Practice: imported {} player path samples from macro.",
                    g_macroTrajectory.size()
                );
                FLAlertLayer::create(
                    "Macro Imported",
                    fmt::format(
                        "Loaded {} player-position samples. New Start Positions will use the recorded path's Y values where the macro has coverage.",
                        g_macroTrajectory.size()
                    ).c_str(),
                    "OK"
                )->show();
            }
        );
    }

    float estimateGameplayYFromObjects(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_player1 || !editor->m_objects || !std::isfinite(x)) {
            return 0.f;
        }

        // A recorded player path is the strongest source: it shows where the
        // player actually travelled rather than guessing from object layout.
        float macroY = 0.f;
        if (getMacroYAtX(editor, x, macroY)) return macroY;

        const float fallbackY = editor->m_player1->getPositionY();
        constexpr float SAMPLE_RANGE = 540.f;
        constexpr float ROUTE_MARKER_MAX_DISTANCE = 360.f;
        constexpr float ROUTE_CLUSTER_RADIUS = 90.f;
        constexpr float HAZARD_CLUSTER_RADIUS = 75.f;
        constexpr float TWO_LANE_MIN_SEPARATION = 120.f;
        constexpr float SECOND_LANE_WEIGHT = 0.60f;

        struct YSample {
            float x;
            float y;
            float weight;
        };
        struct YCluster {
            float y;
            float score;
            int objectCount;
        };

        std::vector<YSample> routeSamples;
        std::vector<YSample> hazardSamples;
        std::vector<YSample> transitionSamples;

        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) continue;

            // The real position includes offsets already applied by the editor.
            const CCPoint objectPosition = object->getRealPosition();
            const float dx = std::abs(objectPosition.x - x);
            if (!std::isfinite(objectPosition.x) || !std::isfinite(objectPosition.y) ||
                dx > SAMPLE_RANGE) {
                continue;
            }

            const auto type = object->m_objectType;
            const float proximity = 1.f / (1.f + dx / 240.f);

            if (isInteractive(type)) {
                // Rings, pads, and orbs are points the player is expected to reach.
                routeSamples.push_back({ objectPosition.x, objectPosition.y, proximity });
            }
            else if (isHazard(type)) {
                hazardSamples.push_back({ objectPosition.x, objectPosition.y, proximity });
            }
            else if (isTransition(type)) {
                // A portal's center is only a weak clue because its opening spans an area.
                transitionSamples.push_back({ objectPosition.x, objectPosition.y, proximity });
            }
        }

        // Prefer the nearest route marker. Average only markers at a similar
        // height so separate jumps or lanes are not mixed into one median.
        if (!routeSamples.empty()) {
            const auto nearest = std::min_element(
                routeSamples.begin(),
                routeSamples.end(),
                [x](const auto& a, const auto& b) {
                    return std::abs(a.x - x) < std::abs(b.x - x);
                }
            );

            // A distant marker may belong to a different part of the level.
            if (std::abs(nearest->x - x) <= ROUTE_MARKER_MAX_DISTANCE) {
                float totalWeight = 0.f;
                float weightedY = 0.f;
                for (const auto& sample : routeSamples) {
                    if (std::abs(sample.y - nearest->y) > ROUTE_CLUSTER_RADIUS) continue;
                    if (std::abs(sample.x - nearest->x) > ROUTE_MARKER_MAX_DISTANCE) continue;
                    totalWeight += sample.weight;
                    weightedY += sample.y * sample.weight;
                }

                return totalWeight > 0.f ? weightedY / totalWeight : nearest->y;
            }
        }

        // If there are no route markers, infer the local lane from hazard rows.
        // Similar upper/lower rows indicate a corridor, so use the space between them.
        if (!hazardSamples.empty()) {
            std::vector<YCluster> clusters;
            for (const auto& anchor : hazardSamples) {
                float score = 0.f;
                float weightedY = 0.f;
                int objectCount = 0;

                for (const auto& sample : hazardSamples) {
                    const float dy = std::abs(sample.y - anchor.y);
                    if (dy > HAZARD_CLUSTER_RADIUS) continue;

                    const float verticalWeight = 1.f - dy / HAZARD_CLUSTER_RADIUS;
                    const float weight = sample.weight * verticalWeight;
                    score += weight;
                    weightedY += sample.y * weight;
                    ++objectCount;
                }

                if (score > 0.f) {
                    clusters.push_back({ weightedY / score, score, objectCount });
                }
            }

            std::sort(clusters.begin(), clusters.end(), [](const auto& a, const auto& b) {
                return a.score > b.score;
            });

            // Only infer a corridor when both upper and lower hazard rows
            // are supported by multiple objects. A lone spike row does not
            // tell us where the player is: it may be on the floor or ceiling.
            if (!clusters.empty() &&
                clusters.front().objectCount >= 2 &&
                clusters.front().score >= 1.0f) {
                const auto& strongest = clusters.front();

                for (size_t i = 1; i < clusters.size(); ++i) {
                    const auto& other = clusters[i];
                    if (other.objectCount < 2) continue;
                    if (std::abs(strongest.y - other.y) < TWO_LANE_MIN_SEPARATION) continue;

                    if (other.score >= strongest.score * SECOND_LANE_WEIGHT) {
                        return (strongest.y + other.y) * 0.5f;
                    }
                    break;
                }
            }
        }

        // Portals are a last-resort clue; their vertical placement is less
        // precise than an object the player must actually touch.
        if (!transitionSamples.empty()) {
            const auto nearest = std::min_element(
                transitionSamples.begin(),
                transitionSamples.end(),
                [x](const auto& a, const auto& b) {
                    return std::abs(a.x - x) < std::abs(b.x - x);
                }
            );
            if (std::abs(nearest->x - x) <= 300.f) return nearest->y;
        }

        return fallbackY;
    }

    CCPoint getGameplayPositionAtX(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_player1 || !std::isfinite(x)) {
            return { x, 0.f };
        }

        return { x, estimateGameplayYFromObjects(editor, x) };
    }

    bool addStartPosition(LevelEditorLayer* editor, const CCPoint& position, const char* label) {
        if (!editor || !editor->m_player1 || !editor->m_objects) return false;
        if (!std::isfinite(position.x) || !std::isfinite(position.y) ||
            position.x <= 0.f || hasStartPositionNear(editor, position.x)) {
            return false;
        }

        auto start = typeinfo_cast<StartPosObject*>(
            editor->createObject(START_POS_OBJECT_ID, position, false)
        );
        if (!start) {
            log::error("StartPos Practice: failed to create {} Start Position.", label);
            return false;
        }

        start->setStartPos(position);
        log::info(
            "StartPos Practice: placed {} Start Position at x={:.1f}, y={:.1f}.",
            label,
            position.x,
            position.y
        );
        return true;
    }



    bool beginPlayerPathRecording(PlayLayer* layer) {
        if (!layer) {
            g_lastSaveError = "The playtest layer is not available. Close the pause menu and try again.";
            return false;
        }
        if (!layer->m_level) {
            g_lastSaveError = "The active level data is not available yet. Resume the playtest and try Record again.";
            return false;
        }

        g_recordedTrajectory.clear();
        g_recordingLevelID = layer->m_level->m_levelID;
        g_recordingLevelName = layer->m_level->m_levelName;
        g_isRecording = true;

        // The player object can briefly be unavailable while the pause layer is
        // being constructed. Start recording anyway and capture as soon as it
        // becomes available in PlayLayer::update.
        log::info("StartPos Practice: recording armed for level '{}' (ID {}). Waiting for player updates.",
            g_recordingLevelName, g_recordingLevelID);
        return true;
    }

    void capturePlayerPathFrame(PlayLayer* layer) {
        if (!g_isRecording || !layer || !layer->m_level) return;

        // Keep the level-ID guard, but don't compare the level name every frame:
        // Geode/game level-name strings can be transient while the play layer is
        // being initialized. The level ID is the stable recording identity.
        if (layer->m_level->m_levelID != g_recordingLevelID) return;

        auto player = layer->m_player1;
        if (!player) return;

        const CCPoint position = player->getPosition();
        if (std::isfinite(position.x) && std::isfinite(position.y) && position.x >= 0.f) {
            if (g_recordedTrajectory.empty()) {
                log::info("StartPos Practice: first player position captured at ({:.2f}, {:.2f}).",
                    position.x, position.y);
            }
            g_recordedTrajectory.push_back({ position.x, position.y });
        }
    }

    bool stopAndSavePlayerPath(PlayLayer* layer) {
        g_lastSaveError.clear();
        if (!g_isRecording) return false;
        if (!layer || !layer->m_level) {
            g_lastSaveError = "No active play layer was found. The recording is still active; pause again and retry Stop Rec.";
            log::error("StartPos Practice: no active play layer; the recording remains active so it can be saved later.");
            return false;
        }
        if (layer->m_level->m_levelID != g_recordingLevelID ||
            layer->m_level->m_levelName != g_recordingLevelName) {
            g_lastSaveError = "The active level changed during recording. The recording is still active, but it cannot be saved to a different level.";
            log::error("StartPos Practice: the active level no longer matches the recorded level; refusing to save against the wrong level.");
            return false;
        }
        if (g_recordedTrajectory.empty()) {
            g_isRecording = false;
            g_lastSaveError = "No player-position samples were captured. Start recording, resume the game, and play for a little while before stopping.";
            log::warn("StartPos Practice: no player-position samples were captured.");
            return false;
        }

        // Sort by X so the samples can be interpolated by horizontal position.
        // Do not reject short recordings: saving a partial path is still useful.
        std::vector<TrajectorySample> sorted = g_recordedTrajectory;
        std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return a.x < b.x;
        });

        std::vector<TrajectorySample> merged;
        for (const auto& sample : sorted) {
            if (!merged.empty() && std::abs(merged.back().x - sample.x) < 0.01f) {
                merged.back().y = (merged.back().y + sample.y) * 0.5f;
            } else {
                merged.push_back(sample);
            }
        }

        auto macroDirectory = Mod::get()->getSaveDir() / "macros";
        auto directoryResult = geode::utils::file::createDirectoryAll(macroDirectory);
        if (!directoryResult) {
            g_lastSaveError = fmt::format("Could not create the macros folder: {}", macroDirectory.string());
            log::error("StartPos Practice: couldn't create the macros save directory: {}",
                macroDirectory.string());
            return false;
        }

        auto path = macroDirectory / "recorded-player-path.json";
        std::ostringstream json;
        json << "{\n  \"format\": \"startpos-practice-path-v1\","
             << "\n  \"framerate\": 240,"
             << "\n  \"levelID\": " << g_recordingLevelID << ","
             << "\n  \"positions\": [\n";
        for (size_t i = 0; i < merged.size(); ++i) {
            const auto& sample = merged[i];
            json << "    {\"xpos\": " << std::fixed << std::setprecision(3) << sample.x
                 << ", \"ypos\": " << sample.y << "}";
            json << (i + 1 < merged.size() ? ",\n" : "\n");
        }
        json << "  ]\n}\n";

        // Use Geode's safe writer so a failed/partial filesystem write does not
        // leave a truncated macro behind. Keep recording enabled on write failure
        // so the user can pause again and retry.
        auto writeResult = geode::utils::file::writeStringSafe(path, json.str());
        if (!writeResult) {
            g_lastSaveError = fmt::format("Could not write the macro file to: {}", path.string());
            log::error("StartPos Practice: safe write failed for macro file: {}",
                path.string());
            return false;
        }

        const size_t rawSampleCount = g_recordedTrajectory.size();
        g_macroTrajectory = std::move(merged);
        g_recordedTrajectory.clear();
        g_macroLevelID = g_recordingLevelID;
        g_macroLevelName = g_recordingLevelName;
        g_lastSavedMacroPath = path.string();
        g_isRecording = false;

        const float horizontalCoverage = g_macroTrajectory.size() > 1
            ? g_macroTrajectory.back().x - g_macroTrajectory.front().x
            : 0.f;
        log::info(
            "StartPos Practice: saved {} unique player-position samples ({} raw samples, {:.1f} X units) to {}.",
            g_macroTrajectory.size(),
            rawSampleCount,
            horizontalCoverage,
            path.string()
        );
        return true;
    }

    void generatePracticePositions(LevelEditorLayer* editor) {
        if (!editor || !editor->m_player1 || !editor->m_objects || !editor->m_level) {
            log::warn("StartPos Practice: editor is not ready; skipping generation.");
            return;
        }

        const LevelExtent extent = getLevelExtent(editor);
        float endX = editor->m_levelLength;
        if (!std::isfinite(endX) || endX <= 0.f) {
            endX = extent.rightmostObjectX + LEGACY_END_WALL_PADDING;
        }
        if (!std::isfinite(endX) || endX <= 0.f) {
            log::warn("StartPos Practice: couldn't determine the level length.");
            return;
        }

        // Coverage positions provide a simple route through the entire level.
        // Difficulty positions add focused practice before dense/challenging parts.
        int addedCoverage = 0;
        for (float progress : { 0.25f, 0.50f, 0.75f }) {
            const CCPoint position = getPositionForProgress(editor, progress, extent);
            if (addStartPosition(editor, position, "coverage")) ++addedCoverage;
        }

        const auto difficultyStarts = findDifficultyStarts(editor, endX);
        int addedDifficulty = 0;
        for (float x : difficultyStarts) {
            if (addStartPosition(editor, getGameplayPositionAtX(editor, x), "difficulty")) {
                ++addedDifficulty;
            }
        }

        log::info(
            "StartPos Practice: generation finished. Added {} coverage and {} difficulty positions ({} difficulty candidates found).",
            addedCoverage,
            addedDifficulty,
            difficultyStarts.size()
        );
    }
}

class $modify(StartPosPracticePlayLayer, PlayLayer) {
    void update(float dt) {
        PlayLayer::update(dt);
        capturePlayerPathFrame(this);
    }

    void levelComplete() {
        if (g_isRecording && stopAndSavePlayerPath(this)) {
            log::info("StartPos Practice: saved player path on level completion.");
        }
        PlayLayer::levelComplete();
    }

    void onQuit() {
        if (g_isRecording && stopAndSavePlayerPath(this)) {
            log::info("StartPos Practice: saved player path when leaving playtest.");
        }
        PlayLayer::onQuit();
    }
};

class $modify(StartPosPracticePauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();

        if (!PlayLayer::get()) return;

        const bool recording = g_isRecording;
        const auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto sprite = ButtonSprite::create(
            recording ? "Stop Rec" : "Record",
            "bigFont.fnt",
            recording ? "GJ_button_06.png" : "GJ_button_01.png",
            0.6f
        );
        if (!sprite) return;
        sprite->setScale(0.45f);

        auto button = CCMenuItemSpriteExtra::create(
            sprite,
            this,
            menu_selector(StartPosPracticePauseLayer::onToggleRecording)
        );
        button->setID("startpos-practice-recording-button"_spr);

        auto menu = CCMenu::create();
        menu->setID("startpos-practice-recording-menu"_spr);
        menu->addChild(button);
        menu->setPosition({ winSize.width - 90.f, 45.f });
        this->addChild(menu, 1000);
    }

    void onToggleRecording(CCObject* sender) {
        auto layer = PlayLayer::get();
        if (!layer) return;

        if (!g_isRecording) {
            if (!beginPlayerPathRecording(layer)) {
                FLAlertLayer::create(
                    "Couldn't Start Recording",
                    g_lastSaveError.c_str(),
                    "OK"
                )->show();
                return;
            }
            if (sender) static_cast<CCNode*>(sender)->setVisible(false);
            FLAlertLayer::create(
                "Recording Armed",
                "Recording is armed. Resume the playtest; player positions will be captured automatically once gameplay updates. Pause again and press Stop Rec when you are done.",
                "OK"
            )->show();
            return;
        }

        const bool saved = stopAndSavePlayerPath(layer);
        if (sender) static_cast<CCNode*>(sender)->setVisible(false);
        if (saved) {
            FLAlertLayer::create(
                "Macro Saved",
                (g_macroTrajectory.size() >= 2
                    ? fmt::format("Saved {} unique position samples to:\n{}\n\nThe path is loaded and ready for Place SPs.",
                        g_macroTrajectory.size(), g_lastSavedMacroPath).c_str()
                    : fmt::format("The macro file was saved to:\n{}\n\nOnly one distinct X position was captured, so this path is saved but cannot yet guide Start Position placement. Record while moving through more of the level.",
                        g_lastSavedMacroPath).c_str()),
                "OK"
            )->show();
        } else {
            const std::string message = g_lastSaveError.empty()
                ? "The recording could not be saved. If the file write failed, the recording is still active; pause again and press Stop Rec to retry."
                : g_lastSaveError;
            FLAlertLayer::create(
                "Recording Not Saved",
                message.c_str(),
                "OK"
            )->show();
        }
    }
};

class $modify(StartPosPracticeEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        // Keep the placer manual: opening a level should never add objects by itself.
        // A saved macro stays cached, but its level ID/name are checked before use.
        const auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto placeSprite = ButtonSprite::create(
            "Place",
            "bigFont.fnt",
            "GJ_button_05.png",
            0.55f
        );
        auto loadSprite = ButtonSprite::create(
            "Load",
            "bigFont.fnt",
            "GJ_button_05.png",
            0.55f
        );
        if (!placeSprite || !loadSprite) {
            log::error("StartPos Practice: couldn't create the editor buttons.");
            return true;
        }

        auto placeButton = CCMenuItemSpriteExtra::create(
            placeSprite,
            this,
            menu_selector(StartPosPracticeEditorUI::onPlaceStartPositions)
        );
        placeButton->setID("startpos-practice-place-button"_spr);

        auto loadButton = CCMenuItemSpriteExtra::create(
            loadSprite,
            this,
            menu_selector(StartPosPracticeEditorUI::onLoadMacro)
        );
        loadButton->setID("startpos-practice-load-macro-button"_spr);

        auto menu = CCMenu::create();
        menu->setID("startpos-practice-menu"_spr);
        menu->addChild(loadButton);
        menu->addChild(placeButton);
        menu->alignItemsHorizontallyWithPadding(8.f);
        // Keep the controls to the left of the editor's right-hand tool buttons.
        menu->setPosition({ winSize.width - 160.f, winSize.height * 0.5f });
        menu->setZOrder(1000);
        this->addChild(menu, 1000);

        return true;
    }

    void onPlaceStartPositions(CCObject*) {
        log::info("StartPos Practice: manual Start Position placement requested.");
        generatePracticePositions(m_editorLayer);
    }

    void onLoadMacro(CCObject*) {
        log::info("StartPos Practice: opening macro file picker.");
        importMacroPath(m_editorLayer);
    }


};
