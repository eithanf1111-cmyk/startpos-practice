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


    float estimateGameplayYFromObjects(LevelEditorLayer* editor, float x) {
        if (!editor || !editor->m_player1 || !editor->m_objects || !std::isfinite(x)) {
            return 0.f;
        }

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

        // Keep the placer manual: opening a level should never add objects by itself.
        const auto winSize = CCDirector::sharedDirector()->getWinSize();

        auto buttonSprite = ButtonSprite::create(
            "Place SPs",
            "bigFont.fnt",
            "GJ_button_05.png",
            0.7f
        );
        if (!buttonSprite) {
            log::error("StartPos Practice: couldn't create the editor button.");
            return true;
        }

        auto button = CCMenuItemSpriteExtra::create(
            buttonSprite,
            this,
            menu_selector(StartPosPracticeEditorUI::onPlaceStartPositions)
        );
        button->setID("startpos-practice-place-button"_spr);

        auto menu = CCMenu::create();
        menu->setID("startpos-practice-menu"_spr);
        menu->addChild(button);
        menu->setPosition({ winSize.width / 2.f, winSize.height - 85.f });
        menu->setZOrder(1000);
        this->addChild(menu, 1000);

        return true;
    }

    void onPlaceStartPositions(CCObject*) {
        log::info("StartPos Practice: manual Start Position placement requested.");
        generatePracticePositions(m_editorLayer);
    }
};
