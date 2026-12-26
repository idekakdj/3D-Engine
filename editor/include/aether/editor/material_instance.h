// aether/editor/material_instance.h — the editor's names for gameplay/material_instance.h (material
// instances are scene data that games load too, so the code lives in the gameplay layer).
#pragma once

#include "aether/gameplay/material_instance.h"

namespace aether::editor {

using gameplay::bind_material_instances;
using gameplay::is_material_instance_id;
using gameplay::kPrimaryMaterialSlot;
using gameplay::make_material_instance;
using gameplay::material_data_hash;
using gameplay::material_from_json;
using gameplay::material_instance_id;
using gameplay::material_slot_target;
using gameplay::material_to_json;
using gameplay::MaterialInstanceComponent;
using gameplay::parse_asset_id;
using gameplay::remove_material_instance;
using gameplay::set_material_slot_target;

} // namespace aether::editor
