#include "novex_info.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"

static const char *NOVEX_VERSION = "0.1.0";

NOVEXInfo *NOVEXInfo::singleton = nullptr;

NOVEXInfo *NOVEXInfo::get_singleton() {
    return singleton;
}

NOVEXInfo::NOVEXInfo() {
    singleton = this;
}

NOVEXInfo::~NOVEXInfo() {
    if (singleton == this) {
        singleton = nullptr;
    }
}

String NOVEXInfo::engine_name() const {
    return "NOVEX Engine";
}

String NOVEXInfo::engine_version() const {
    return NOVEX_VERSION;
}

Dictionary NOVEXInfo::get_build_information() const {
    Dictionary info;

    Dictionary godot_version = ::Engine::get_singleton()->get_version_info();

    info["engine_name"] = engine_name();
    info["engine_version"] = engine_version();

    info["base_engine"] = "Godot";
    info["base_engine_version"] = godot_version["string"];
    info["base_engine_status"] = godot_version["status"];
    info["base_engine_build"] = godot_version["build"];
    info["base_engine_hash"] = godot_version["hash"];

    return info;
}

void NOVEXInfo::_bind_methods() {
    ClassDB::bind_method(D_METHOD("engine_name"), &NOVEXInfo::engine_name);
    ClassDB::bind_method(D_METHOD("engine_version"), &NOVEXInfo::engine_version);
    ClassDB::bind_method(D_METHOD("get_build_information"), &NOVEXInfo::get_build_information);
}
