#pragma once

#include "core/templates/hash_map.h"
#include "core/templates/hash_set.h"
#include "scene/3d/node_3d.h"

class GeometryInstance3D;

class WorldStreamer3D : public Node3D {
    GDCLASS(WorldStreamer3D, Node3D);

    struct ShadowEntry {
        ObjectID id;
        int original = 0;
    };

    struct Chunk {
        Vector3i coords;
        String path;
        Node *node = nullptr; // null while still loading
        int tier = 0; // 0 = full, 1 = lite (shadows off), 2 = hidden + processing disabled
        bool proxy = false; // true = merged far-distance (HLOD) version of the chunk
        Vector<ShadowEntry> shadow_backup;
    };

    // Something the world must be loaded around: the main target, extra targets (AI cars) or route samples.
    struct Focus {
        Vector3i cell;
        int radius = 0;
        bool primary = false; // gets the forward bias
        bool is_target = false; // counts for visibility / lite tiers (route samples do not)
    };

    struct CellDist {
        float dist = 0.0f; // squared distance minus forward bias
        Vector3i cell;
        bool proxy = false;
        bool operator<(const CellDist &p_other) const { return dist < p_other.dist; }
    };

    struct UnloadEntry {
        int64_t key = 0;
        int dist = 0;
        bool operator<(const UnloadEntry &p_other) const { return dist > p_other.dist; } // farthest first
    };

    Vector3 chunk_size = Vector3(64, 64, 64);
    int load_radius = 4;
    int unload_margin = 1;
    bool ignore_y = true;
    String chunk_dir;
    NodePath target_path;
    int max_requests_in_flight = 4;
    int max_instantiations_per_frame = 1;
    int active_radius = 64; // chunks beyond this are kept loaded but hidden (64 = effectively off)
    int proxy_radius = 0; // > load_radius: merged HLOD proxies are streamed out to this radius (0 = off)
    int lite_radius = 64; // chunks beyond this (and inside active_radius) lose shadows (64 = effectively off)
    float forward_bias = 1.5f; // loads chunks in the travel direction first
    int max_unloads_per_frame = 1;
    float instantiate_budget_ms = 4.0f;
    int ready_radius = 1; // area_ready fires when this radius around the target is loaded

    // Floating origin: when the target gets this far from (0,0,0), the streamer, the target, the extra targets
    // and origin_shift_nodes are all moved back by whole chunks. Chunk coordinates (streamer-local) never change.
    float origin_shift_threshold = 0.0f; // metres, 0 = off
    Array origin_shift_nodes; // NodePaths of other top-level nodes living in the world frame (camera rig, Path3D, ...)
    Vector3 origin_offset; // total distance everything has been moved so far
    int origin_shift_count = 0;
    float last_shift_ms = 0.0f;

    Array extra_targets; // NodePaths, e.g. AI cars
    int extra_target_radius = 2;
    NodePath preload_path; // Path3D (race track) to preload ahead along
    float preload_distance = 150.0f; // metres ahead along the path, 0 = off
    int preload_radius = 1;

    HashMap<int64_t, Chunk> chunks; // loading or loaded
    HashSet<int64_t> missing; // cells with no chunk file
    Vector<CellDist> to_request;
    Vector<Focus> foci;
    Vector<Vector3i> last_extra_cells;
    Vector<Vector3i> route_cells;
    int request_head = 0;
    int pending_count = 0;
    Vector3i last_cell;
    bool has_last_cell = false;
    bool dirty = true;
    bool unload_pending = false;
    bool area_is_ready = false;
    float last_instantiate_ms = 0.0f;
    float slowest_instantiate_ms = 0.0f;
    Vector3 last_focus; // streamer-local
    Vector3 heading; // smoothed travel direction, streamer-local, y = 0
    bool has_last_focus = false;

    static int64_t _key(const Vector3i &p_cell);
    static int64_t _proxy_key(const Vector3i &p_cell);
    static void _collect_geometry(Node *p_node, Vector<GeometryInstance3D *> &r_out);
    String _chunk_path(const Vector3i &p_cell, bool p_proxy = false) const;
    int _proxy_excess(const Vector3i &p_coords) const;
    void _refresh_proxy_visibility(const Vector3i &p_coords);
    int _dist2(const Vector3i &p_a, const Vector3i &p_b) const;
    bool _get_focus(Vector3 &r_pos) const;
    Node3D *_get_focus_node() const;
    void _collect_shift_roots(Vector<Node3D *> &r_roots);
    void _check_origin_shift(bool p_force);
    void _shift_origin(const Vector3 &p_shift);
    int _min_excess(const Vector3i &p_coords) const;
    int _tier_for(const Vector3i &p_coords) const;
    void _collect_foci(const Vector3i &p_center, const Vector<Vector3i> &p_extra_cells);
    void _update_route(const Vector3 &p_world);
    void _unload_far();
    void _rebuild_requests();
    void _issue_requests();
    void _poll_pending();
    void _clear_all();
    void _set_chunk_tier(Chunk &r_chunk, int p_tier, bool p_emit);
    void _apply_lite(Chunk &r_chunk, bool p_lite);
    void _update_tiers();
    void _update();

protected:
    void _notification(int p_what);
    static void _bind_methods();

public:
    void set_chunk_size(const Vector3 &p_size);
    Vector3 get_chunk_size() const;
    void set_load_radius(int p_radius);
    int get_load_radius() const;
    void set_unload_margin(int p_margin);
    int get_unload_margin() const;
    void set_ignore_y(bool p_ignore);
    bool get_ignore_y() const;
    void set_chunk_dir(const String &p_dir);
    String get_chunk_dir() const;
    void set_target(const NodePath &p_path);
    NodePath get_target() const;
    void set_max_requests_in_flight(int p_count);
    int get_max_requests_in_flight() const;
    void set_max_instantiations_per_frame(int p_count);
    int get_max_instantiations_per_frame() const;

    void set_active_radius(int p_radius);
    int get_active_radius() const;
    void set_proxy_radius(int p_radius);
    int get_proxy_radius() const;
    void set_lite_radius(int p_radius);
    int get_lite_radius() const;
    void set_forward_bias(float p_bias);
    float get_forward_bias() const;
    void set_max_unloads_per_frame(int p_count);
    int get_max_unloads_per_frame() const;
    void set_instantiate_budget_ms(float p_ms);
    float get_instantiate_budget_ms() const;
    void set_ready_radius(int p_radius);
    int get_ready_radius() const;

    void set_origin_shift_threshold(float p_meters);
    float get_origin_shift_threshold() const;
    void set_origin_shift_nodes(const Array &p_nodes);
    Array get_origin_shift_nodes() const;
    Vector3 get_origin_offset() const;
    Vector3 get_true_position(const Vector3 &p_global) const;
    Vector3 get_global_from_true(const Vector3 &p_true) const;
    void shift_origin_now();

    void set_extra_targets(const Array &p_targets);
    Array get_extra_targets() const;
    void set_extra_target_radius(int p_radius);
    int get_extra_target_radius() const;
    void set_preload_path(const NodePath &p_path);
    NodePath get_preload_path() const;
    void set_preload_distance(float p_distance);
    float get_preload_distance() const;
    void set_preload_radius(int p_radius);
    int get_preload_radius() const;

    Vector3i get_coords_for_point(const Vector3 &p_point) const;
    Node *get_chunk(const Vector3i &p_coords) const;
    bool is_chunk_loaded(const Vector3i &p_coords) const;
    bool is_chunk_active(const Vector3i &p_coords) const;
    bool is_area_ready(int p_radius) const;
    float get_load_progress() const;
    Dictionary get_debug_stats() const;
    void reset_debug_stats();
    int get_loaded_chunk_count() const;
    int get_pending_chunk_count() const;
    void refresh();
};
