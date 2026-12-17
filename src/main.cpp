#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>

#include <algorithm>
#include <cmath>

using namespace geode::prelude;

namespace {
    constexpr int START_POS_OBJECT_ID = 31;
    constexpr float LEGACY_END_WALL_PADDING = 355.f;
    constexpr float GAME_TICKS_PER_SECOND = 240.f;

    struct LevelExtent {
        float rightmostObjectX = 0.f;
        float oldEstimatedHalfwayX = 0.f;
    };

    LevelExtent getLevelExtent(LevelEditorLayer* editor) {
        LevelExtent extent;

        if (!editor || !editor->m_objects) {
            return extent;
        }

        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) {
                continue;
            }

            extent.rightmostObjectX = std::max(
                extent.rightmostObjectX,
                object->getPositionX()
            );
        }

        extent.oldEstimatedHalfwayX = extent.rightmostObjectX * 0.5f;
        return extent;
    }

    float getHalfwayX(LevelEditorLayer* editor, const LevelExtent& extent) {
        if (!editor || !editor->m_level) {
            return -1.f;
        }

        // In 2.2+, m_timestamp stores the successful verification duration
        // in 240 Hz ticks. The vanilla percentage is elapsed level time /
        // this duration, so 50% is half of the stored verification time.
        //
        // Use the editor's own time-to-position conversion. It uses the
        // game's timeline data, including speed portals and TimeWarp.
        const int verifiedTicks = editor->m_level->m_timestamp;
        if (verifiedTicks > 0) {
            const float halfwayTime =
                static_cast<float>(verifiedTicks) /
                (GAME_TICKS_PER_SECOND * 2.f);

            const CCPoint halfwayPosition = editor->posForTime(halfwayTime);

            if (std::isfinite(halfwayPosition.x) && halfwayPosition.x > 0.f) {
                log::info(
                    "StartPos Practice: verified-time midpoint is {:.3f}s ({} ticks), x={:.1f}.",
                    halfwayTime,
                    verifiedTicks,
                    halfwayPosition.x
                );
                return halfwayPosition.x;
            }

            log::warn(
                "StartPos Practice: game's time-to-position conversion returned an invalid X; trying spatial fallback."
            );
        }

        // Unverified / legacy levels use position-based percentage.
        // m_levelLength is the game's calculated spatial endpoint (end wall),
        // so this also includes the empty distance after the final object.
        if (std::isfinite(editor->m_levelLength) && editor->m_levelLength > 0.f) {
            log::info(
                "StartPos Practice: no verification timestamp; using half of spatial level length {:.1f}.",
                editor->m_levelLength
            );
            return editor->m_levelLength * 0.5f;
        }

        // Last-resort fallback for an editor state where m_levelLength
        // has not been initialized yet.
        if (extent.rightmostObjectX > 0.f) {
            const float estimatedEnd =
                extent.rightmostObjectX + LEGACY_END_WALL_PADDING;
            log::warn(
                "StartPos Practice: m_levelLength unavailable; using last-object fallback."
            );
            return estimatedEnd * 0.5f;
        }

        return -1.f;
    }

    void addHalfwayStartPosition(LevelEditorLayer* editor) {
        if (!editor || !editor->m_player1 || !editor->m_objects || !editor->m_level) {
            log::warn("StartPos Practice: editor is not ready; skipping placement.");
            return;
        }

        const LevelExtent extent = getLevelExtent(editor);
        const float halfwayX = getHalfwayX(editor, extent);

        if (!std::isfinite(halfwayX) || halfwayX <= 0.f) {
            log::warn("StartPos Practice: couldn't determine the 50% position.");
            return;
        }

        const CCPoint startPosition = {
            halfwayX,
            editor->m_player1->getPositionY()
        };

        // If the previous version placed its Start Position at rightmostX / 2,
        // move that old generated position instead of leaving a stale duplicate.
        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID != START_POS_OBJECT_ID) {
                continue;
            }

            if (std::abs(object->getPositionX() - halfwayX) < 1.f) {
                log::info("StartPos Practice: a Start Position already exists at the calculated 50% point.");
                return;
            }

            if (extent.oldEstimatedHalfwayX > 0.f &&
                std::abs(object->getPositionX() - extent.oldEstimatedHalfwayX) < 1.f) {
                if (auto start = typeinfo_cast<StartPosObject*>(object)) {
                    start->setPosition(startPosition);
                    start->setStartPos(startPosition);
                    log::info(
                        "StartPos Practice: moved the previous estimated Start Position to x={:.1f}.",
                        halfwayX
                    );
                    return;
                }
            }
        }

        auto start = typeinfo_cast<StartPosObject*>(
            editor->createObject(START_POS_OBJECT_ID, startPosition, false)
        );

        if (!start) {
            log::error("StartPos Practice: failed to create the Start Position object.");
            return;
        }

        start->setStartPos(startPosition);
        log::info("StartPos Practice: placed a Start Position at x={:.1f} (50% time/position).", halfwayX);
    }
}

class $modify(StartPosPracticeEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        // Defer one frame so the editor and its timeline are initialized.
        this->scheduleOnce(schedule_selector(StartPosPracticeEditorUI::placeStartPosition), 0.f);
        return true;
    }

    void placeStartPosition(float) {
        addHalfwayStartPosition(m_editorLayer);
    }
};
