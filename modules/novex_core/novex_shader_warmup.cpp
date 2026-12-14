#include "novex_shader_warmup.h"

#include "core/config/engine.h"
#include "core/io/dir_access.h"
#include "core/io/resource_loader.h"
#include "core/object/class_db.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/cpu_particles_3d.h"
#include "scene/3d/gpu_particles_3d.h"
#include "scene/3d/mesh_instance_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/3d/primitive_meshes.h"
#include "scene/resources/packed_scene.h"

int ShaderWarmup3D::_item_count() const {
    return queue.size() + materials.size();
}

void ShaderWarmup3D::_build_queue() {
    queue.clear();
    for (int i = 0; i < scene_paths.size(); i++) {
        if (!scene_paths[i].is_empty()) {
            queue.push_back(scene_paths[i]);
        }
    }
    if (scene_folder.is_empty()) {
        return;
    }
    Ref<DirAccess> da = DirAccess::open(scene_folder);
    if (da.is_null()) {
        WARN_PRINT(vformat("ShaderWarmup3D: cannot open folder %s", scene_folder));
        return;
    }
    PackedStringArray files = da->get_files();
    files.sort();
    for (int i = 0; i < files.size(); i++) {
        String f = files[i];
        if (f.ends_with(".remap")) {
            f = f.trim_suffix(".remap"); // exported projects list scenes as .tscn.remap
        }
        const String ext = f.get_extension();
        if (ext == "tscn" || ext == "scn") {
            queue.push_back(scene_folder.path_join(f));
        }
    }
}

// Particle systems only compile their draw pipelines once they actually emit.
void ShaderWarmup3D::_enable_particles(Node *p_node) {
    GPUParticles3D *gp = Object::cast_to<GPUParticles3D>(p_node);
    if (gp) {
        gp->set_emitting(true);
    }
    CPUParticles3D *cp = Object::cast_to<CPUParticles3D>(p_node);
    if (cp) {
        cp->set_emitting(true);
    }
    for (int i = 0; i < p_node->get_child_count(); i++) {
        _enable_particles(p_node->get_child(i));
    }
}

void ShaderWarmup3D::_spawn(int p_index) {
    if (p_index < queue.size()) {
        Ref<PackedScene> ps = ResourceLoader::load(queue[p_index]);
        if (ps.is_null()) {
            WARN_PRINT(vformat("ShaderWarmup3D: could not load %s", queue[p_index]));
            return;
        }
        Node *n = ps->instantiate();
        if (!n) {
            return;
        }
        holder->add_child(n);
        _enable_particles(n);
        return;
    }

    Ref<Material> m = materials[p_index - queue.size()];
    if (m.is_null()) {
        return;
    }
    Ref<SphereMesh> sphere;
    sphere.instantiate();
    sphere->set_radius(0.3f);
    sphere->set_height(0.6f);
    MeshInstance3D *mi = memnew(MeshInstance3D);
    mi->set_mesh(sphere);
    mi->set_material_override(m);
    holder->add_child(mi);
}

void ShaderWarmup3D::_clear_batch() {
    if (!holder) {
        return;
    }
    for (int i = holder->get_child_count() - 1; i >= 0; i--) {
        Node *c = holder->get_child(i);
        holder->remove_child(c);
        c->queue_free();
    }
}

void ShaderWarmup3D::_place(Camera3D *p_cam) {
    if (!holder || !holder->is_inside_tree()) {
        return;
    }
    const Transform3D cam = p_cam->get_global_transform();
    holder->set_global_transform(Transform3D(cam.basis, cam.xform(Vector3(0, 0, -distance))));
}

void ShaderWarmup3D::_step() {
    Viewport *vp = get_viewport();
    Camera3D *cam = vp ? vp->get_camera_3d() : nullptr;
    if (!cam) {
        if (++no_camera_frames > 120) {
            _finish(true); // no camera to draw with, do not block the loading screen forever
        }
        return;
    }

    if (frames_left > 0) {
        frames_left--;
        _place(cam);
        return;
    }

    _clear_batch();
    const int total = _item_count();
    if (next_item >= total) {
        _finish(true);
        return;
    }

    const int end = MIN(total, next_item + batch_size);
    for (; next_item < end; next_item++) {
        _spawn(next_item);
    }
    _place(cam);
    frames_left = frames_per_batch;

    progress = (float)next_item / (float)total;
    emit_signal(SNAME("progress_changed"), progress);
}

void ShaderWarmup3D::_finish(bool p_emit) {
    const bool was_running = running;
    running = false;
    set_process_internal(false);
    if (holder) {
        _clear_batch();
        holder->queue_free();
        holder = nullptr;
    }
    if (p_emit && was_running) {
        progress = 1.0f;
        emit_signal(SNAME("progress_changed"), progress);
        emit_signal(SNAME("finished"));
    }
}

void ShaderWarmup3D::start() {
    if (running || !is_inside_tree()) {
        return;
    }
    _build_queue();
    next_item = 0;
    frames_left = 0;
    no_camera_frames = 0;
    progress = 0.0f;

    if (_item_count() == 0) {
        progress = 1.0f;
        emit_signal(SNAME("finished"));
        return;
    }

    running = true;
    holder = memnew(Node3D);
    holder->set_name("WarmupHolder");
    holder->set_as_top_level(true);
    add_child(holder);
    set_process_internal(true);
}

void ShaderWarmup3D::cancel() {
    if (running) {
        _finish(false);
    }
}

bool ShaderWarmup3D::is_running() const { return running; }
float ShaderWarmup3D::get_progress() const { return progress; }

void ShaderWarmup3D::_notification(int p_what) {
    switch (p_what) {
        case NOTIFICATION_READY: {
            if (Engine::get_singleton()->is_editor_hint()) {
                return;
            }
            if (auto_start) {
                call_deferred(SNAME("start"));
            }
        } break;

        case NOTIFICATION_INTERNAL_PROCESS: {
            if (running) {
                _step();
            }
        } break;

        case NOTIFICATION_EXIT_TREE: {
            if (running) {
                _finish(false);
            }
        } break;
    }
}

void ShaderWarmup3D::set_scene_paths(const PackedStringArray &p_paths) { scene_paths = p_paths; }
PackedStringArray ShaderWarmup3D::get_scene_paths() const { return scene_paths; }

void ShaderWarmup3D::set_scene_folder(const String &p_folder) { scene_folder = p_folder; }
String ShaderWarmup3D::get_scene_folder() const { return scene_folder; }

void ShaderWarmup3D::set_materials(const Array &p_materials) { materials = p_materials; }
Array ShaderWarmup3D::get_materials() const { return materials; }

void ShaderWarmup3D::set_batch_size(int p_size) { batch_size = CLAMP(p_size, 1, 16); }
int ShaderWarmup3D::get_batch_size() const { return batch_size; }

void ShaderWarmup3D::set_frames_per_batch(int p_frames) { frames_per_batch = CLAMP(p_frames, 1, 10); }
int ShaderWarmup3D::get_frames_per_batch() const { return frames_per_batch; }

void ShaderWarmup3D::set_distance(float p_distance) { distance = CLAMP(p_distance, 0.5f, 20.0f); }
float ShaderWarmup3D::get_distance() const { return distance; }

void ShaderWarmup3D::set_auto_start(bool p_auto) { auto_start = p_auto; }
bool ShaderWarmup3D::get_auto_start() const { return auto_start; }

void ShaderWarmup3D::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_scene_paths", "paths"), &ShaderWarmup3D::set_scene_paths);
    ClassDB::bind_method(D_METHOD("get_scene_paths"), &ShaderWarmup3D::get_scene_paths);
    ClassDB::bind_method(D_METHOD("set_scene_folder", "folder"), &ShaderWarmup3D::set_scene_folder);
    ClassDB::bind_method(D_METHOD("get_scene_folder"), &ShaderWarmup3D::get_scene_folder);
    ClassDB::bind_method(D_METHOD("set_materials", "materials"), &ShaderWarmup3D::set_materials);
    ClassDB::bind_method(D_METHOD("get_materials"), &ShaderWarmup3D::get_materials);
    ClassDB::bind_method(D_METHOD("set_batch_size", "size"), &ShaderWarmup3D::set_batch_size);
    ClassDB::bind_method(D_METHOD("get_batch_size"), &ShaderWarmup3D::get_batch_size);
    ClassDB::bind_method(D_METHOD("set_frames_per_batch", "frames"), &ShaderWarmup3D::set_frames_per_batch);
    ClassDB::bind_method(D_METHOD("get_frames_per_batch"), &ShaderWarmup3D::get_frames_per_batch);
    ClassDB::bind_method(D_METHOD("set_distance", "distance"), &ShaderWarmup3D::set_distance);
    ClassDB::bind_method(D_METHOD("get_distance"), &ShaderWarmup3D::get_distance);
    ClassDB::bind_method(D_METHOD("set_auto_start", "auto_start"), &ShaderWarmup3D::set_auto_start);
    ClassDB::bind_method(D_METHOD("get_auto_start"), &ShaderWarmup3D::get_auto_start);

    ClassDB::bind_method(D_METHOD("start"), &ShaderWarmup3D::start);
    ClassDB::bind_method(D_METHOD("cancel"), &ShaderWarmup3D::cancel);
    ClassDB::bind_method(D_METHOD("is_running"), &ShaderWarmup3D::is_running);
    ClassDB::bind_method(D_METHOD("get_progress"), &ShaderWarmup3D::get_progress);

    ADD_PROPERTY(PropertyInfo(Variant::PACKED_STRING_ARRAY, "scene_paths"), "set_scene_paths", "get_scene_paths");
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "scene_folder", PROPERTY_HINT_DIR), "set_scene_folder", "get_scene_folder");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "materials", PROPERTY_HINT_TYPE_STRING, itos(Variant::OBJECT) + "/" + itos(PROPERTY_HINT_RESOURCE_TYPE) + ":Material"), "set_materials", "get_materials");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "batch_size", PROPERTY_HINT_RANGE, "1,16,1"), "set_batch_size", "get_batch_size");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "frames_per_batch", PROPERTY_HINT_RANGE, "1,10,1"), "set_frames_per_batch", "get_frames_per_batch");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "distance", PROPERTY_HINT_RANGE, "0.5,20,0.5,suffix:m"), "set_distance", "get_distance");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "auto_start"), "set_auto_start", "get_auto_start");

    ADD_SIGNAL(MethodInfo("progress_changed", PropertyInfo(Variant::FLOAT, "progress")));
    ADD_SIGNAL(MethodInfo("finished"));
}
