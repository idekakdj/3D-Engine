// terrain_tool.h — PRIVATE: the editor's terrain brush state (panel_terrain.cpp).
#pragma once

#include "aether/gameplay/terrain_edit.h"

#include <memory>
#include <string>

namespace aether::editor {

struct TerrainTool {
    bool                                     active = false;
    u64                                      target = 0; // uuid of the terrain being sculpted
    gameplay::TerrainBrush                   brush;
    std::unique_ptr<gameplay::TerrainStroke> stroke;    // while the mouse button is held
    bool                                     flatten_pick = true; // Flatten to the height under the first click
    bool                                     flatten_picked = false; // for this stroke
    // generator
    f32  hill_height = 14.0f;
    f32  hill_spacing = 60.0f;
    int  hill_seed = 1;
    std::string texture_path; // content-relative image for the layer being edited
    f64  last_step_ms = 0.0;  // CPU time of the last brush application
};

} // namespace aether::editor
