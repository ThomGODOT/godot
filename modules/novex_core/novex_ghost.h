#pragma once

#include "scene/main/node.h"

class Node3D;

class GhostRecorder : public Node {
    GDCLASS(GhostRecorder, Node);

    NodePath target_path;
    float sample_rate = 30.0f;
    bool recording = false;
    double accum = 0.0;
    PackedFloat32Array samples; // 7 floats per sample: position xyz, quaternion xyzw

    Node3D *_get_target() const;
    void _sample();

protected:
    void _notification(int p_what);
    static void _bind_methods();

public:
    void set_target(const NodePath &p_path);
    NodePath get_target() const;
    void set_sample_rate(float p_rate);
    float get_sample_rate() const;

    void start();
    void stop();
    bool is_recording() const;
    void clear();
    int get_sample_count() const;
    float get_duration() const;
    PackedFloat32Array get_data() const;
};

class GhostPlayer : public Node {
    GDCLASS(GhostPlayer, Node);

    NodePath target_path;
    PackedFloat32Array data; // [0] = sample rate, then 7 floats per sample
    float rate = 30.0f;
    int count = 0;
    bool playing = false;
    bool loop = false;
    float speed = 1.0f;
    double time = 0.0;

    Node3D *_get_target() const;
    void _apply(double p_time);

protected:
    void _notification(int p_what);
    static void _bind_methods();

public:
    void set_target(const NodePath &p_path);
    NodePath get_target() const;
    void set_loop(bool p_loop);
    bool get_loop() const;
    void set_speed(float p_speed);
    float get_speed() const;

    bool load_data(const PackedFloat32Array &p_data);
    void play();
    void stop();
    bool is_playing() const;
    void seek(float p_seconds);
    float get_duration() const;
};
