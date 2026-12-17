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

        // Defer one frame so the editor and its timeline are initialized.
        this->scheduleOnce(schedule_selector(StartPosPracticeEditorUI::generatePositions), 0.f);
        return true;
    }

    void generatePositions(float) {
        generatePracticePositions(m_editorLayer);
    }
};
