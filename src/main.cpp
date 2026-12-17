#include <Geode/Geode.hpp>
#include <Geode/modify/EditorUI.hpp>

using namespace geode::prelude;

namespace {
    constexpr int START_POS_OBJECT_ID = 31;

    void addHalfwayStartPosition(LevelEditorLayer* editor) {
        if (!editor || !editor->m_player1 || !editor->m_objects) {
            log::warn("StartPos Practice: editor is not ready; skipping placement.");
            return;
        }

        // Avoid adding another copy if the editor is initialized more than once.
        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (object && object->m_objectID == START_POS_OBJECT_ID) {
                log::info("StartPos Practice: this level already has a Start Position.");
                return;
            }
        }

        // Estimate the level's horizontal extent from its placed objects.
        // Start positions themselves are excluded from this calculation.
        float rightmostX = 0.f;
        for (auto object : CCArrayExt<GameObject*>(editor->m_objects)) {
            if (!object || object->m_objectID == START_POS_OBJECT_ID) continue;
            rightmostX = std::max(rightmostX, object->getPositionX());
        }

        if (rightmostX <= 0.f) {
            log::warn("StartPos Practice: couldn't determine the level length.");
            return;
        }

        const float halfwayX = rightmostX * 0.5f;
        const CCPoint playerPosition = editor->m_player1->getPosition();
        const CCPoint startPosition = { halfwayX, playerPosition.y };

        auto start = typeinfo_cast<StartPosObject*>(
            editor->createObject(START_POS_OBJECT_ID, startPosition, false)
        );

        if (!start) {
            log::error("StartPos Practice: failed to create the Start Position object.");
            return;
        }

        // Match the Start Position's initial player state to the editor's current player.
        start->setStartPos(startPosition);
        log::info("StartPos Practice: placed a Start Position at x={:.1f} (estimated 50%).", halfwayX);
    }
}

class $modify(StartPosPracticeEditorUI, EditorUI) {
    bool init(LevelEditorLayer* editor) {
        if (!EditorUI::init(editor)) return false;

        // EditorUI is created after the level's objects have been loaded.
        // Defer one frame so the editor and player are fully initialized.
        this->scheduleOnce(schedule_selector(StartPosPracticeEditorUI::placeStartPosition), 0.f);
        return true;
    }

    void placeStartPosition(float) {
        addHalfwayStartPosition(m_editorLayer);
    }
};
