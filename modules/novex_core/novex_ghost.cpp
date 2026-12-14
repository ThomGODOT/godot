#include "novex_ghost.h"

#include "core/object/class_db.h"
#include "scene/3d/node_3d.h"

// ---------------- GhostRecorder ----------------

Node3D *GhostRecorder::_get_target() const {
    if (target_path.is_empty() || !is_inside_tree()) {
        return nullptr;
    }
    return Object::cast_to<Node3D>(get_node_or_null(target_path));
}

void GhostRecorder::_sample() {
    Node3D *t = _get_target();
    if (!t || !t->is_inside_tree()) {
        return;
    }
    const Transform3D xf = t->get_global_transform();
    const Quaternion q = xf.basis.get_rotation_quaternion();
    samples.push_back(xf.origin.x);
    samples.push_back(xf.origin.y);
    samples.push_back(xf.origin.z);
    samples.push_back(q.x);
    samples.push_back(q.y);
    samples.push_back(q.z);
    samples.push_back(q.w);
}

void GhostRecorder::_notification(int p_what) {
    if (p_what == NOTIFICATION_INTERNAL_PHYSICS_PROCESS) {
        if (!recording) {
            return;
        }
        const double interval = 1.0 / sample_rate;
        accum += get_physics_process_delta_time();
        while (accum >= interval) {
            accum -= interval;
            _sample();
        }
    }
}

void GhostRecorder::set_target(const NodePath &p_path) { target_path = p_path; }
NodePath GhostRecorder::get_target() const { return target_path; }

void GhostRecorder::set_sample_rate(float p_rate) { sample_rate = CLAMP(p_rate, 5.0f, 120.0f); }
float GhostRecorder::get_sample_rate() const { return sample_rate; }

void GhostRecorder::start() {
    samples.clear();
    accum = 0.0;
    recording = true;
    _sample();
    set_physics_process_internal(true);
}

void GhostRecorder::stop() {
    recording = false;
    set_physics_process_internal(false);
}

bool GhostRecorder::is_recording() const { return recording; }

void GhostRecorder::clear() {
    samples.clear();
    accum = 0.0;
}

int GhostRecorder::get_sample_count() const { return samples.size() / 7; }

float GhostRecorder::get_duration() const {
    const int n = get_sample_count();
    return n > 1 ? (n - 1) / sample_rate : 0.0f;
}

PackedFloat32Array GhostRecorder::get_data() const {
    PackedFloat32Array out;
    out.resize(samples.size() + 1);
    float *w = out.ptrw();
    w[0] = sample_rate;
    const float *r = samples.ptr();
    for (int i = 0; i < samples.size(); i++) {
        w[i + 1] = r[i];
    }
    return out;
}

void GhostRecorder::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_target", "path"), &GhostRecorder::set_target);
    ClassDB::bind_method(D_METHOD("get_target"), &GhostRecorder::get_target);
    ClassDB::bind_method(D_METHOD("set_sample_rate", "rate"), &GhostRecorder::set_sample_rate);
    ClassDB::bind_method(D_METHOD("get_sample_rate"), &GhostRecorder::get_sample_rate);
    ClassDB::bind_method(D_METHOD("start"), &GhostRecorder::start);
    ClassDB::bind_method(D_METHOD("stop"), &GhostRecorder::stop);
    ClassDB::bind_method(D_METHOD("is_recording"), &GhostRecorder::is_recording);
    ClassDB::bind_method(D_METHOD("clear"), &GhostRecorder::clear);
    ClassDB::bind_method(D_METHOD("get_sample_count"), &GhostRecorder::get_sample_count);
    ClassDB::bind_method(D_METHOD("get_duration"), &GhostRecorder::get_duration);
    ClassDB::bind_method(D_METHOD("get_data"), &GhostRecorder::get_data);

    ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_target", "get_target");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "sample_rate", PROPERTY_HINT_RANGE, "5,120,1,suffix:Hz"), "set_sample_rate", "get_sample_rate");
}

// ---------------- GhostPlayer ----------------

Node3D *GhostPlayer::_get_target() const {
    if (target_path.is_empty() || !is_inside_tree()) {
        return nullptr;
    }
    return Object::cast_to<Node3D>(get_node_or_null(target_path));
}

void GhostPlayer::_apply(double p_time) {
    Node3D *t = _get_target();
    if (!t || count < 1) {
        return;
    }
    const double f = p_time * rate;
    int i0 = (int)Math::floor(f);
    int i1;
    float w;
    if (i0 >= count - 1) {
        i0 = count - 1;
        i1 = i0;
        w = 0.0f;
    } else {
        if (i0 < 0) {
            i0 = 0;
        }
        i1 = i0 + 1;
        w = (float)(f - i0);
    }

    const float *d = data.ptr() + 1;
    const float *a = d + i0 * 7;
    const float *b = d + i1 * 7;

    const Vector3 pos = Vector3(a[0], a[1], a[2]).lerp(Vector3(b[0], b[1], b[2]), w);
    const Quaternion qa(a[3], a[4], a[5], a[6]);
    const Quaternion qb(b[3], b[4], b[5], b[6]);
    const Quaternion q = qa.slerp(qb, w);

    t->set_global_transform(Transform3D(Basis(q), pos));
}

void GhostPlayer::_notification(int p_what) {
    if (p_what == NOTIFICATION_INTERNAL_PROCESS) {
        if (!playing || count < 1) {
            return;
        }
        time += get_process_delta_time() * speed;
        const double duration = get_duration();
        if (duration > 0.0) {
            if (loop) {
                while (time >= duration) {
                    time -= duration;
                }
            } else if (time >= duration) {
                time = duration;
                playing = false;
                set_process_internal(false);
            }
        }
        _apply(time);
    }
}

void GhostPlayer::set_target(const NodePath &p_path) {
    target_path = p_path;
}

NodePath GhostPlayer::get_target() const {
    return target_path;
}

void GhostPlayer::set_loop(bool p_loop) {
    loop = p_loop;
}

bool GhostPlayer::get_loop() const {
    return loop;
}

void GhostPlayer::set_speed(float p_speed) {
    speed = CLAMP(p_speed, 0.0f, 8.0f);
}

float GhostPlayer::get_speed() const {
    return speed;
}

bool GhostPlayer::load_data(const PackedFloat32Array &p_data) {
    if (p_data.size() < 1 || (p_data.size() - 1) % 7 != 0) {
        return false;
    }

    const float *raw = p_data.ptr();
    if (raw[0] <= 0.0f) {
        return false;
    }

    data = p_data;
    rate = raw[0];
    count = (p_data.size() - 1) / 7;
    time = 0.0;
    playing = false;
    set_process_internal(false);
    return true;
}

void GhostPlayer::play() {
    if (count < 1) {
        return;
    }
    playing = true;
    set_process_internal(true);
}

void GhostPlayer::stop() {
    playing = false;
    set_process_internal(false);
}

bool GhostPlayer::is_playing() const {
    return playing;
}

void GhostPlayer::seek(float p_seconds) {
    time = CLAMP((double)p_seconds, 0.0, get_duration());
    _apply(time);
}

float GhostPlayer::get_duration() const {
    return count > 1 ? (count - 1) / rate : 0.0f;
}

void GhostPlayer::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_target", "path"), &GhostPlayer::set_target);
    ClassDB::bind_method(D_METHOD("get_target"), &GhostPlayer::get_target);
    ClassDB::bind_method(D_METHOD("set_loop", "loop"), &GhostPlayer::set_loop);
    ClassDB::bind_method(D_METHOD("get_loop"), &GhostPlayer::get_loop);
    ClassDB::bind_method(D_METHOD("set_speed", "speed"), &GhostPlayer::set_speed);
    ClassDB::bind_method(D_METHOD("get_speed"), &GhostPlayer::get_speed);
    ClassDB::bind_method(D_METHOD("load_data", "data"), &GhostPlayer::load_data);
    ClassDB::bind_method(D_METHOD("play"), &GhostPlayer::play);
    ClassDB::bind_method(D_METHOD("stop"), &GhostPlayer::stop);
    ClassDB::bind_method(D_METHOD("is_playing"), &GhostPlayer::is_playing);
    ClassDB::bind_method(D_METHOD("seek", "seconds"), &GhostPlayer::seek);
    ClassDB::bind_method(D_METHOD("get_duration"), &GhostPlayer::get_duration);

    ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_target", "get_target");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "loop"), "set_loop", "get_loop");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "speed", PROPERTY_HINT_RANGE, "0.1,8,0.1"), "set_speed", "get_speed");
}

