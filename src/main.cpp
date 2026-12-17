#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>

#include <algorithm>
#include <cmath>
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
                const CCPoint estimated = getGameplayPositionAtX(editor, timelinePosition.x);
                const float y = std::abs(timelinePosition.y) > 1.f
                    ? timelinePosition.y
                    : estimated.y;
                return { timelinePosition.x, y };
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
            case GameObjectType::YellowJumpRing:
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


    float estimateGameplayYFromObjects(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_player1 || !editor->m_objects) return 0.f;

        const float fallbackY = editor->m_player1->getPositionY();
        constexpr float SAMPLE_RANGE = 360.f;

        struct YSample {
            float y;
            float weight;
            bool routeMarker;
        };
        std::vector<YSample> samples;
        int routeMarkerCount = 0;
        int hazardCount = 0;

        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) continue;

            const float dx = std::abs(object->getPositionX() - x);
            if (!std::isfinite(dx) || dx > SAMPLE_RANGE) continue;

            const auto type = object->m_objectType;
            float weight = 0.f;
            bool routeMarker = false;

            // Rings, pads, and portals are the strongest available clues to
            // the vertical lane the player is expected to use.
            if (isInteractive(type)) {
                weight = 3.f;
                routeMarker = true;
            } else if (isTransition(type)) {
                weight = 2.5f;
                routeMarker = true;
            } else if (isHazard(type)) {
                // Hazards are weaker clues: their Y is an obstacle location,
                // not necessarily the player's exact center.
                weight = 0.35f;
                ++hazardCount;
            }

            if (weight <= 0.f) continue;
            if (routeMarker) ++routeMarkerCount;

            const float proximityWeight = 1.f - 0.6f * (dx / SAMPLE_RANGE);
            const float y = object->getPositionY();
            if (!std::isfinite(y)) continue;
            samples.push_back({ y, weight * proximityWeight, routeMarker });
        }

        if (samples.empty() || (routeMarkerCount == 0 && hazardCount < 3)) {
            return fallbackY;
        }

        std::sort(samples.begin(), samples.end(), [](const auto& a, const auto& b) {
            return a.y < b.y;
        });

        float totalWeight = 0.f;
        for (const auto& sample : samples) totalWeight += sample.weight;
        if (totalWeight <= 0.f) return fallbackY;

        float accumulated = 0.f;
        float medianY = fallbackY;
        for (const auto& sample : samples) {
            accumulated += sample.weight;
            if (accumulated >= totalWeight * 0.5f) {
                medianY = sample.y;
                break;
            }
        }

        float clusteredWeight = 0.f;
        for (const auto& sample : samples) {
            if (std::abs(sample.y - medianY) <= 75.f) {
                clusteredWeight += sample.weight;
            }
        }

        // If objects are spread across multiple vertical lanes, don't pretend
        // that their average is a reliable player position.
        if (clusteredWeight < totalWeight * 0.55f && routeMarkerCount < 2) {
            return fallbackY;
        }

        if (std::abs(medianY - fallbackY) < 25.f) return fallbackY;
        return medianY;
    }

    CCPoint getGameplayPositionAtX(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_player1 || !std::isfinite(x)) {
            return { x, 0.f };
        }

        float y = estimateGameplayYFromObjects(editor, x);

        // Use Geometry Dash's own time/position conversion first. It can
        // preserve vertical offsets introduced by rotated gameplay. For
        // ordinary sections it may return y=0, so the object-layout estimate
        // above remains the fallback.
        const float time = editor->timeForPos({ x, 0.f }, 0, 0, false, 0);
        if (std::isfinite(time) && time >= 0.f) {
            const CCPoint timelinePosition = editor->posForTime(time);
            if (std::isfinite(timelinePosition.x) &&
                std::isfinite(timelinePosition.y) &&
                std::abs(timelinePosition.x - x) <= 180.f &&
                std::abs(timelinePosition.y) > 1.f) {
                y = timelinePosition.y;
            }
        }

        return { x, y };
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

class $modify(StartPosPracticeEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        // Defer one frame so the editor and its timeline are initialized.
        this->scheduleOnce(schedule_selector(StartPosPracticeEditorUI::generatePositions), 0.f);
        return true;
    }

    void generatePositions(float) {
        generatePracticePositions(m_editorLayer);
    }
};
