#pragma once

#include "scene/main/node.h"

class Camera3D;
class Node3D;

// Draws effect scenes and materials in front of the camera for a few frames (behind your loading screen),
// so the driver compiles their pipelines now instead of the first time they appear in a race.
class ShaderWarmup3D : public Node {
    GDCLASS(ShaderWarmup3D, Node);

    PackedStringArray scene_paths; // scenes to draw (smoke, sparks, skid marks, crash effects, props...)
    String scene_folder; // every .tscn/.scn directly inside this folder is warmed up too
    Array materials; // materials to draw on a small sphere
    int batch_size = 3; // items drawn at the same time
    int frames_per_batch = 2; // frames each batch stays visible
    float distance = 3.0f; // metres in front of the camera
    bool auto_start = false;

    Vector<String> queue; // scene_paths + folder contents, built in start()
    bool running = false;
    int next_item = 0;
    int frames_left = 0;
    int no_camera_frames = 0;
    float progress = 0.0f;
    Node3D *holder = nullptr;

    int _item_count() const;
    void _build_queue();
    void _spawn(int p_index);
    void _clear_batch();
    void _place(Camera3D *p_cam);
    void _step();
    void _finish(bool p_emit);
    static void _enable_particles(Node *p_node);

protected:
    void _notification(int p_what);
    static void _bind_methods();

public:
    void set_scene_paths(const PackedStringArray &p_paths);
    PackedStringArray get_scene_paths() const;
    void set_scene_folder(const String &p_folder);
    String get_scene_folder() const;
    void set_materials(const Array &p_materials);
    Array get_materials() const;
    void set_batch_size(int p_size);
    int get_batch_size() const;
    void set_frames_per_batch(int p_frames);
    int get_frames_per_batch() const;
    void set_distance(float p_distance);
    float get_distance() const;
    void set_auto_start(bool p_auto);
    bool get_auto_start() const;

    void start();
    void cancel();
    bool is_running() const;
    float get_progress() const;
};
