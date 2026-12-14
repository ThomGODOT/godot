#include "register_types.h"

#include "novex_ghost.h"
#include "novex_world_streamer.h"
#include "novex_shader_warmup.h"
#include "novex_info.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"

#include "core/os/memory.h"

static NOVEXInfo *novex_info = nullptr;

void initialize_novex_core_module(ModuleInitializationLevel p_level) {
    if (p_level == MODULE_INITIALIZATION_LEVEL_SCENE) {
        GDREGISTER_CLASS(NOVEXInfo);
        GDREGISTER_CLASS(WorldStreamer3D);
	GDREGISTER_CLASS(ShaderWarmup3D);
        GDREGISTER_CLASS(GhostRecorder);
        GDREGISTER_CLASS(GhostPlayer);

        novex_info = memnew(NOVEXInfo);

        Engine::get_singleton()->add_singleton(
            Engine::Singleton("NOVEX", novex_info)
        );
    }
}

void uninitialize_novex_core_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }

    if (novex_info != nullptr) {
        Engine::get_singleton()->remove_singleton("NOVEX");

        memdelete(novex_info);
        novex_info = nullptr;
    }
}
