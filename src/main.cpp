#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>
#include <Geode/modify/PlayLayer.hpp>
#include <Geode/modify/GJBaseGameLayer.hpp>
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
#include <limits>
#include <string_view>
#include <vector>

using namespace geode::prelude;

namespace {
    constexpr int START_POS_OBJECT_ID = 31;
    constexpr float LEGACY_END_WALL_PADDING = 355.f;
    constexpr float GAME_TICKS_PER_SECOND = 240.f;

    constexpr float EXISTING_STARTPOS_TOLERANCE = 40.f;
    constexpr float MIN_SECTION_SECONDS = 7.f;
    constexpr float MAX_SECTION_SECONDS = 25.f;
    constexpr float DEFAULT_UNVERIFIED_SPEED = 300.f;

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
    bool g_hasPendingRecording = false;
    bool g_isSavingMacro = false;
    GJBaseGameLayer* g_activeGameplayLayer = nullptr;
    int g_recordingLevelID = 0;
    std::string g_recordingLevelName;
    std::vector<TrajectorySample> g_recordedTrajectory;
    std::string g_lastSavedMacroPath;
    std::string g_lastSaveError;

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

    float getSectionBoundaryX(
        LevelEditorLayer* editor,
        float timeSeconds,
        float totalDuration,
        float endX,
        bool hasVerifiedTime
    ) {
        if (hasVerifiedTime && editor) {
            const CCPoint timelinePosition = editor->posForTime(timeSeconds);
            if (std::isfinite(timelinePosition.x) &&
                timelinePosition.x > 0.f &&
                timelinePosition.x < endX) {
                return timelinePosition.x;
            }
        }
        return totalDuration > 0.f
            ? endX * std::clamp(timeSeconds / totalDuration, 0.f, 1.f)
            : -1.f;
    }

    struct TimedAnalysisObject {
        float x = 0.f;
        float time = 0.f;
        GameObjectType type = GameObjectType::Decoration;
    };

    struct TimedSectionBoundary {
        float time = 0.f;
        float x = 0.f;
    };

    float getTimeAtX(
        LevelEditorLayer* editor,
        float x,
        float totalDuration,
        float endX,
        bool hasVerifiedTime
    ) {
        if (!std::isfinite(x) || totalDuration <= 0.f || endX <= 0.f) return -1.f;

        // For verified levels, invert Geometry Dash's own timeline mapping.
        // This accounts for speed changes instead of assuming X is linear in time.
        if (hasVerifiedTime && editor) {
            const float firstX = editor->posForTime(0.f).x;
            const float lastX = editor->posForTime(totalDuration).x;
            if (std::isfinite(firstX) && std::isfinite(lastX) && lastX > firstX &&
                x >= firstX && x <= lastX) {
                float low = 0.f;
                float high = totalDuration;
                for (int iteration = 0; iteration < 28; ++iteration) {
                    const float middle = (low + high) * 0.5f;
                    const float mappedX = editor->posForTime(middle).x;
                    if (!std::isfinite(mappedX)) break;
                    if (mappedX < x) low = middle;
                    else high = middle;
                }
                return (low + high) * 0.5f;
            }
        }

        // Unverified/legacy levels have no trustworthy timeline. Keep their
        // estimates explicitly proportional to editor level length.
        return totalDuration * std::clamp(x / endX, 0.f, 1.f);
    }

    TimedSectionBoundary findBestGameplayBoundary(
        const std::vector<TimedAnalysisObject>& objects,
        float minimumTime,
        float maximumTime,
        float idealTime
    ) {
        TimedSectionBoundary best;
        float bestScore = std::numeric_limits<float>::infinity();

        for (std::size_t i = 0; i < objects.size(); ++i) {
            const auto& candidate = objects[i];
            if (candidate.time < minimumTime || candidate.time > maximumTime) continue;

            // A section should begin at an actual gameplay object after a
            // quieter interval. Score the local object density and spacing,
            // rather than placing every split at a fixed percentage.
            constexpr float ACTIVITY_WINDOW_SECONDS = 0.75f;
            const float windowStart = candidate.time - ACTIVITY_WINDOW_SECONDS;
            const float windowEnd = candidate.time + ACTIVITY_WINDOW_SECONDS;
            const auto firstNearby = std::lower_bound(
                objects.begin(), objects.end(), windowStart,
                [](const TimedAnalysisObject& object, float time) {
                    return object.time < time;
                }
            );
            const auto afterNearby = std::upper_bound(
                objects.begin(), objects.end(), windowEnd,
                [](float time, const TimedAnalysisObject& object) {
                    return time < object.time;
                }
            );
            const float localDensity = static_cast<float>(
                std::distance(firstNearby, afterNearby)
            );

            const float previousGap = i > 0
                ? candidate.time - objects[i - 1].time : 0.f;
            const float nextGap = i + 1 < objects.size()
                ? objects[i + 1].time - candidate.time : 0.f;

            float score = localDensity * 2.f
                - std::min(previousGap, 2.5f) * 2.f
                - std::min(nextGap, 2.5f) * 0.5f
                + std::abs(candidate.time - idealTime) * 0.08f;

            if (isTransition(candidate.type)) score -= 1.f;

            if (score < bestScore) {
                bestScore = score;
                best = { candidate.time, candidate.x };
            }
        }

        return best;
    }

    std::vector<float> findPracticeSectionBoundaries(
        LevelEditorLayer* editor,
        float endX,
        float& totalDuration,
        bool& usesVerifiedTime
    ) {
        std::vector<float> output;
        if (!editor || !editor->m_level || endX <= 0.f) return output;

        const int verifiedTicks = editor->m_level->m_timestamp;
        usesVerifiedTime = verifiedTicks > 0;
        totalDuration = usesVerifiedTime
            ? static_cast<float>(verifiedTicks) / GAME_TICKS_PER_SECOND
            : endX / DEFAULT_UNVERIFIED_SPEED;

        if (!std::isfinite(totalDuration) || totalDuration <= 0.f) {
            totalDuration = 0.f;
            return output;
        }

        if (totalDuration < MIN_SECTION_SECONDS) {
            log::info(
                "StartPos Practice: level duration {:.2f}s is shorter than one minimum section; keeping it as one section.",
                totalDuration
            );
            return output;
        }

        const auto analysisObjects = collectAnalysisObjects(editor, endX);
        std::vector<TimedAnalysisObject> timedObjects;
        timedObjects.reserve(analysisObjects.size());

        for (const auto& object : analysisObjects) {
            const float time = getTimeAtX(
                editor, object.x, totalDuration, endX, usesVerifiedTime
            );
            if (!std::isfinite(time) || time < 0.f || time > totalDuration) continue;
            timedObjects.push_back({ object.x, time, object.type });
        }

        std::sort(timedObjects.begin(), timedObjects.end(),
            [](const auto& a, const auto& b) { return a.time < b.time; });

        // First find natural section starts:
        //  - a new gameplay sequence after at least 1.5 seconds without a
        //    hazard/interaction, and
        //  - a gameplay transition portal (mode, gravity, size, etc.).
        // These positions come from actual level objects, not level percentages.
        constexpr float NATURAL_GAP_SECONDS = 1.5f;
        constexpr float BOUNDARY_DEDUPE_SECONDS = 0.35f;
        std::vector<TimedSectionBoundary> naturalBoundaries;
        float previousObjectTime = -1.f;

        for (const auto& object : timedObjects) {
            if (previousObjectTime >= 0.f &&
                object.time - previousObjectTime >= NATURAL_GAP_SECONDS) {
                naturalBoundaries.push_back({ object.time, object.x });
            }

            if (isTransition(object.type)) {
                naturalBoundaries.push_back({ object.time, object.x });
            }
            previousObjectTime = object.time;
        }

        std::sort(naturalBoundaries.begin(), naturalBoundaries.end(),
            [](const auto& a, const auto& b) { return a.time < b.time; });

        std::vector<TimedSectionBoundary> uniqueNaturalBoundaries;
        for (const auto& boundary : naturalBoundaries) {
            if (boundary.time <= 0.1f ||
                boundary.time >= totalDuration - 0.1f ||
                boundary.x <= 0.f || boundary.x >= endX) {
                continue;
            }

            if (!uniqueNaturalBoundaries.empty() &&
                boundary.time - uniqueNaturalBoundaries.back().time <
                    BOUNDARY_DEDUPE_SECONDS) {
                continue;
            }
            uniqueNaturalBoundaries.push_back(boundary);
        }

        // Keep the natural boundaries, plus the level's beginning and end.
        // Short natural sections are merged with the adjacent section that
        // produces the best-sized combined interval. Any resulting long
        // interval is split afterwards.
        std::vector<TimedSectionBoundary> mergedBoundaries;
        mergedBoundaries.reserve(uniqueNaturalBoundaries.size() + 2);
        mergedBoundaries.push_back({ 0.f, 0.f });
        mergedBoundaries.insert(
            mergedBoundaries.end(),
            uniqueNaturalBoundaries.begin(),
            uniqueNaturalBoundaries.end()
        );
        mergedBoundaries.push_back({ totalDuration, endX });

        auto mergeScore = [](float mergedDuration, float untouchedNeighborDuration) {
            const float overflow = std::max(0.f, mergedDuration - MAX_SECTION_SECONDS);
            const float shortNeighborPenalty =
                untouchedNeighborDuration > 0.f &&
                untouchedNeighborDuration < MIN_SECTION_SECONDS ? 8.f : 0.f;
            return overflow * 20.f +
                std::abs(mergedDuration - 16.f) +
                shortNeighborPenalty;
        };

        if (mergedBoundaries.size() > 2) {
            while (true) {
                int shortestSection = -1;
                float shortestDuration = MIN_SECTION_SECONDS;
                for (std::size_t i = 0; i + 1 < mergedBoundaries.size(); ++i) {
                    const float duration =
                        mergedBoundaries[i + 1].time - mergedBoundaries[i].time;
                    if (duration < shortestDuration) {
                        shortestDuration = duration;
                        shortestSection = static_cast<int>(i);
                    }
                }

                if (shortestSection < 0 || mergedBoundaries.size() <= 2) break;

                const std::size_t i = static_cast<std::size_t>(shortestSection);
                const bool canMergeLeft = i > 0;
                const bool canMergeRight = i + 2 < mergedBoundaries.size();
                bool mergeLeft = canMergeLeft;

                if (canMergeLeft && canMergeRight) {
                    const float leftCombined =
                        mergedBoundaries[i + 1].time - mergedBoundaries[i - 1].time;
                    const float rightCombined =
                        mergedBoundaries[i + 2].time - mergedBoundaries[i].time;
                    const float untouchedRight =
                        i + 2 < mergedBoundaries.size() - 1
                            ? mergedBoundaries[i + 3].time - mergedBoundaries[i + 2].time
                            : 0.f;
                    const float untouchedLeft =
                        i >= 2
                            ? mergedBoundaries[i - 1].time - mergedBoundaries[i - 2].time
                            : 0.f;

                    mergeLeft = mergeScore(leftCombined, untouchedRight) <=
                        mergeScore(rightCombined, untouchedLeft);
                } else if (!canMergeLeft && canMergeRight) {
                    mergeLeft = false;
                }

                // Removing the start boundary merges the short section left;
                // removing its end boundary merges it right.
                if (mergeLeft) mergedBoundaries.erase(mergedBoundaries.begin() + i);
                else mergedBoundaries.erase(mergedBoundaries.begin() + i + 1);
            }
        }

        // Split each remaining interval longer than 25 seconds. For each
        // split, select the quietest eligible gameplay-object boundary while
        // enforcing 7-25 second limits on both sides. Only use a timeline
        // position when there is no gameplay object in the valid range.
        std::vector<TimedSectionBoundary> finalBoundaries;
        finalBoundaries.reserve(mergedBoundaries.size() + 8);
        finalBoundaries.push_back(mergedBoundaries.front());

        for (std::size_t section = 0; section + 1 < mergedBoundaries.size(); ++section) {
            const auto& sectionStart = mergedBoundaries[section];
            const auto& sectionEnd = mergedBoundaries[section + 1];
            const float sectionDuration = sectionEnd.time - sectionStart.time;
            const int pieces = std::max(
                1,
                static_cast<int>(std::ceil(sectionDuration / MAX_SECTION_SECONDS))
            );

            TimedSectionBoundary previous = sectionStart;
            for (int piece = 1; piece < pieces; ++piece) {
                const int remainingPieces = pieces - piece;
                const float minimumTime = std::max(
                    previous.time + MIN_SECTION_SECONDS,
                    sectionEnd.time - remainingPieces * MAX_SECTION_SECONDS
                );
                const float maximumTime = std::min(
                    previous.time + MAX_SECTION_SECONDS,
                    sectionEnd.time - remainingPieces * MIN_SECTION_SECONDS
                );
                const float idealTime = sectionStart.time +
                    sectionDuration * static_cast<float>(piece) /
                    static_cast<float>(pieces);

                TimedSectionBoundary chosen = findBestGameplayBoundary(
                    timedObjects, minimumTime, maximumTime, idealTime
                );

                if (!std::isfinite(chosen.time) ||
                    chosen.time <= previous.time ||
                    chosen.time >= sectionEnd.time ||
                    !std::isfinite(chosen.x) ||
                    chosen.x <= previous.x ||
                    chosen.x >= sectionEnd.x) {
                    chosen.time = std::clamp(idealTime, minimumTime, maximumTime);
                    chosen.x = getSectionBoundaryX(
                        editor,
                        chosen.time,
                        totalDuration,
                        endX,
                        usesVerifiedTime
                    );
                }

                if (!std::isfinite(chosen.x) ||
                    chosen.x <= previous.x ||
                    chosen.x >= sectionEnd.x) {
                    log::warn(
                        "StartPos Practice: couldn't find a valid split between {:.2f}s and {:.2f}s.",
                        previous.time, sectionEnd.time
                    );
                    continue;
                }

                finalBoundaries.push_back(chosen);
                previous = chosen;
            }

            finalBoundaries.push_back(sectionEnd);
        }

        for (std::size_t i = 1; i + 1 < finalBoundaries.size(); ++i) {
            output.push_back(finalBoundaries[i].x);
            log::info(
                "StartPos Practice: calculated section {} start at {:.2f}s (x={:.1f}).",
                i + 1,
                finalBoundaries[i].time,
                finalBoundaries[i].x
            );
        }

        log::info(
            "StartPos Practice: analyzed {} gameplay objects, found {} natural boundaries, and planned {} sections of 7-25 seconds.",
            timedObjects.size(),
            uniqueNaturalBoundaries.size(),
            finalBoundaries.size() - 1
        );
        return output;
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



    bool beginPlayerPathRecording(GJBaseGameLayer* layer) {
        if (!layer || !layer->m_level) {
            g_lastSaveError = "The active gameplay layer isn't ready. Close the pause menu and try again.";
            return false;
        }
        g_recordedTrajectory.clear();
        g_recordingLevelID = layer->m_level->m_levelID;
        g_recordingLevelName = layer->m_level->m_levelName;
        g_hasPendingRecording = false;
        g_lastSaveError.clear();
        g_isRecording = true;
        log::info("StartPos Practice: recording started for level '{}' (ID {}).",
            g_recordingLevelName, g_recordingLevelID);
        return true;
    }

    void capturePlayerPathFrame(GJBaseGameLayer* layer) {
        if (!g_isRecording || !layer || layer != g_activeGameplayLayer) return;
        if (!layer->m_level || layer->m_level->m_levelID != g_recordingLevelID) return;
        auto player = layer->m_player1;
        if (!player) return;
        const CCPoint position = player->getPosition();
        if (!std::isfinite(position.x) || !std::isfinite(position.y) || position.x < 0.f) return;

        // Practice checkpoints can reset X. Keep recording through those resets.
        if (!g_recordedTrajectory.empty()) {
            const auto& previous = g_recordedTrajectory.back();
            if (std::abs(previous.x - position.x) < 0.01f &&
                std::abs(previous.y - position.y) < 0.01f) return;
        }
        if (g_recordedTrajectory.empty()) {
            log::info("StartPos Practice: first position captured at ({:.2f}, {:.2f}).",
                position.x, position.y);
        }
        g_recordedTrajectory.push_back({ position.x, position.y });
    }

    std::string sanitizeMacroFileName(std::string name) {
        if (name.empty()) name = "player-path";
        for (char& ch : name) {
            const unsigned char value = static_cast<unsigned char>(ch);
            if (value < 32 || ch == '/' || ch == '\\' || ch == ':' || ch == '*' ||
                ch == '?' || ch == '"' || ch == '<' || ch == '>' || ch == '|') ch = '_';
        }
        while (!name.empty() && (name.back() == '.' || name.back() == ' ')) name.pop_back();
        return name.empty() ? "player-path" : name;
    }

    std::vector<TrajectorySample> buildUsablePathSamples(
        std::vector<TrajectorySample> const& recorded
    ) {
        // Keep the newest sample for repeated X positions. This is useful in
        // practice mode where a checkpoint can send the player backwards.
        auto sorted = recorded;
        std::stable_sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) {
            return a.x < b.x;
        });
        std::vector<TrajectorySample> merged;
        merged.reserve(sorted.size());
        for (const auto& sample : sorted) {
            if (!merged.empty() && std::abs(merged.back().x - sample.x) < 0.01f) {
                merged.back().y = sample.y;
            } else {
                merged.push_back(sample);
            }
        }
        return merged;
    }

    std::string makePlayerPathJson(std::vector<TrajectorySample> const& samples, int levelID) {
        std::ostringstream json;
        json << "{\n  \"format\": \"startpos-practice-path-v1\",\n"
             << "  \"framerate\": 240,\n"
             << "  \"levelID\": " << levelID << ",\n"
             << "  \"positions\": [\n";
        for (size_t i = 0; i < samples.size(); ++i) {
            const auto& sample = samples[i];
            json << "    {\"xpos\": " << std::fixed << std::setprecision(3) << sample.x
                 << ", \"ypos\": " << sample.y << "}";
            json << (i + 1 < samples.size() ? ",\n" : "\n");
        }
        json << "  ]\n}\n";
        return json.str();
    }

    void requestPlayerPathSave() {
        if (g_isSavingMacro) return;
        if (g_recordedTrajectory.empty()) {
            g_hasPendingRecording = false;
            g_lastSaveError = "No player positions were captured. Make sure gameplay was running after pressing Record.";
            FLAlertLayer::create("No Macro To Save", g_lastSaveError.c_str(), "OK")->show();
            return;
        }

        geode::utils::file::FilePickOptions options;
        options.filters.push_back({ "StartPos player path (*.json)", { ".json" } });
        auto defaultDirectory = Mod::get()->getSaveDir() / "macros";
        auto directoryResult = geode::utils::file::createDirectoryAll(defaultDirectory);
        if (!directoryResult) {
            g_lastSaveError = fmt::format("Couldn't create the default macros folder: {}",
                defaultDirectory.string());
            g_hasPendingRecording = true;
            FLAlertLayer::create("Couldn't Open Save Dialog", g_lastSaveError.c_str(), "OK")->show();
            return;
        }
        options.defaultPath = defaultDirectory /
            (sanitizeMacroFileName(g_recordingLevelName) + "-player-path.json");

        // Keep the recording until the selected destination is written successfully.
        const auto recordedSnapshot = g_recordedTrajectory;
        const int levelID = g_recordingLevelID;
        const std::string levelName = g_recordingLevelName;
        g_isSavingMacro = true;
        geode::async::spawn(
            geode::utils::file::pick(geode::utils::file::PickMode::SaveFile, options),
            [recordedSnapshot, levelID, levelName](auto result) mutable {
                if (!result) {
                    g_isSavingMacro = false;
                    g_hasPendingRecording = true;
                    g_lastSaveError = "Save was cancelled. Your recording is still in memory; press Save Macro in the pause menu to choose a location.";
                    FLAlertLayer::create("Save Cancelled", g_lastSaveError.c_str(), "OK")->show();
                    return;
                }
                auto selectedPath = result.unwrap();
                if (!selectedPath) {
                    g_isSavingMacro = false;
                    g_hasPendingRecording = true;
                    g_lastSaveError = "Save was cancelled. Your recording is still in memory; press Save Macro in the pause menu to choose a location.";
                    FLAlertLayer::create("Save Cancelled", g_lastSaveError.c_str(), "OK")->show();
                    return;
                }
                auto path = *selectedPath;
                const auto selectedExtension = path.extension();
                if (!selectedExtension || selectedExtension->empty()) path += ".json";
                auto merged = buildUsablePathSamples(recordedSnapshot);
                const std::string json = makePlayerPathJson(merged, levelID);
                auto writeResult = geode::utils::file::writeStringSafe(path, json);
                if (!writeResult) {
                    g_isSavingMacro = false;
                    g_hasPendingRecording = true;
                    g_lastSaveError = fmt::format(
                        "Couldn't write the macro to: {}. Your recording is still in memory; try Save Macro again.",
                        path.string());
                    FLAlertLayer::create("Macro Save Failed", g_lastSaveError.c_str(), "OK")->show();
                    log::error("StartPos Practice: failed to write selected macro path: {}", path.string());
                    return;
                }
                g_macroTrajectory = std::move(merged);
                g_macroLevelID = levelID;
                g_macroLevelName = levelName;
                g_lastSavedMacroPath = path.string();
                g_recordedTrajectory.clear();
                g_isSavingMacro = false;
                g_hasPendingRecording = false;
                const float coverage = g_macroTrajectory.size() > 1
                    ? g_macroTrajectory.back().x - g_macroTrajectory.front().x : 0.f;
                log::info("StartPos Practice: saved {} unique positions ({} raw samples, {:.1f} X units) to {}.",
                    g_macroTrajectory.size(), recordedSnapshot.size(), coverage, path.string());
                FLAlertLayer::create(
                    "Macro Saved",
                    fmt::format("Saved {} unique position samples to:\n{}\n\nThe path is loaded and ready for Place SPs.",
                        g_macroTrajectory.size(), path.string()).c_str(),
                    "OK"
                )->show();
            }
        );
    }

    void stopRecordingAndChooseSavePath() {
        if (g_isRecording) {
            g_isRecording = false;
            g_hasPendingRecording = !g_recordedTrajectory.empty();
            log::info("StartPos Practice: recording stopped with {} raw samples.",
                g_recordedTrajectory.size());
        }
        if (g_hasPendingRecording) requestPlayerPathSave();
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

        float totalDuration = 0.f;
        bool usesVerifiedTime = false;
        const auto sectionBoundaries = findPracticeSectionBoundaries(
            editor, endX, totalDuration, usesVerifiedTime
        );

        int addedSections = 0;
        for (float sectionStartX : sectionBoundaries) {
            // Place the Start Position at the section's exact start coordinate.
            if (addStartPosition(
                editor,
                getGameplayPositionAtX(editor, sectionStartX),
                "section"
            )) {
                ++addedSections;
            }
        }

        const int sectionCount = static_cast<int>(sectionBoundaries.size()) + 1;
        const float averageSectionTime = sectionCount > 0
            ? totalDuration / static_cast<float>(sectionCount)
            : totalDuration;

        log::info(
            "StartPos Practice: section placement finished. Level duration {:.2f}s ({}), {} planned sections, average {:.2f}s, added {} section Start Positions. Section limits: {:.0f}-{:.0f}s.",
            totalDuration,
            usesVerifiedTime ? "verified timestamp" : "estimated from level length",
            sectionCount,
            averageSectionTime,
            addedSections,
            MIN_SECTION_SECONDS,
            MAX_SECTION_SECONDS
        );

        if (totalDuration > 0.f && totalDuration < MIN_SECTION_SECONDS) {
            FLAlertLayer::create(
                "Level Is Shorter Than One Section",
                fmt::format(
                    "This level is {:.1f} seconds long, so it is kept as one section. The minimum section length is 7 seconds.",
                    totalDuration
                ).c_str(),
                "OK"
            )->show();
        } else if (sectionBoundaries.empty()) {
            log::info("StartPos Practice: this level fits into one section; no extra Start Positions are needed.");
        }
    }
}

class $modify(StartPosPracticePlayLayer, PlayLayer) {
    bool init(GJGameLevel* level, bool dontCreateObjects) {
        if (!PlayLayer::init(level, dontCreateObjects)) return false;
        // Cache the exact instance instead of relying on the global accessor.
        g_activeGameplayLayer = this;
        return true;
    }

    void levelComplete() {
        if (g_isRecording || g_hasPendingRecording) stopRecordingAndChooseSavePath();
        PlayLayer::levelComplete();
    }

    void onQuit() {
        if (g_isRecording || g_hasPendingRecording) stopRecordingAndChooseSavePath();
        if (g_activeGameplayLayer == this) g_activeGameplayLayer = nullptr;
        PlayLayer::onQuit();
    }
};

class $modify(StartPosPracticeBaseGameLayer, GJBaseGameLayer) {
    void update(float dt) {
        GJBaseGameLayer::update(dt);
        capturePlayerPathFrame(this);
    }
};

class $modify(StartPosPracticePauseLayer, PauseLayer) {
    void customSetup() {
        PauseLayer::customSetup();
        if (!g_activeGameplayLayer) return;

        const char* title = g_isRecording ? "Stop Rec" :
            (g_hasPendingRecording ? "Save Macro" : "Record");
        const char* texture = g_isRecording ? "GJ_button_06.png" : "GJ_button_01.png";
        const auto winSize = CCDirector::sharedDirector()->getWinSize();
        auto sprite = ButtonSprite::create(title, "bigFont.fnt", texture, 0.6f);
        if (!sprite) return;
        sprite->setScale(0.45f);

        auto button = CCMenuItemSpriteExtra::create(
            sprite, this, menu_selector(StartPosPracticePauseLayer::onToggleRecording)
        );
        button->setID("startpos-practice-recording-button"_spr);
        auto menu = CCMenu::create();
        menu->setID("startpos-practice-recording-menu"_spr);
        menu->addChild(button);
        menu->setPosition({ winSize.width - 90.f, 45.f });
        this->addChild(menu, 1000);
    }

    void onToggleRecording(CCObject* sender) {
        if (!g_activeGameplayLayer) {
            FLAlertLayer::create(
                "Recording Unavailable",
                "The active gameplay layer could not be found. Exit and re-enter the level, then try again.",
                "OK"
            )->show();
            return;
        }
        if (g_isSavingMacro) return;

        if (g_isRecording) {
            if (sender) static_cast<CCNode*>(sender)->setVisible(false);
            stopRecordingAndChooseSavePath();
            return;
        }
        if (g_hasPendingRecording) {
            if (sender) static_cast<CCNode*>(sender)->setVisible(false);
            requestPlayerPathSave();
            return;
        }
        if (!beginPlayerPathRecording(g_activeGameplayLayer)) {
            FLAlertLayer::create("Couldn't Start Recording", g_lastSaveError.c_str(), "OK")->show();
            return;
        }

        if (sender) static_cast<CCNode*>(sender)->setVisible(false);
        FLAlertLayer::create(
            "Recording Started",
            "Recording is active. Resume the level and play; practice checkpoints are supported. Pause again and press Stop Rec when you want to save.",
            "OK"
        )->show();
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
