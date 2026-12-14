#include "novex_world_streamer.h"

#include "core/config/engine.h"
#include "core/object/class_db.h"
#include "core/io/resource_loader.h"
#include "core/os/os.h"
#include "scene/3d/camera_3d.h"
#include "scene/3d/path_3d.h"
#include "scene/3d/visual_instance_3d.h"
#include "scene/main/viewport.h"
#include "scene/resources/curve.h"
#include "scene/resources/packed_scene.h"

int64_t WorldStreamer3D::_key(const Vector3i &p_cell) {
    return ((int64_t)(p_cell.x & 0x1FFFFF) << 42) | ((int64_t)(p_cell.y & 0x1FFFFF) << 21) | (int64_t)(p_cell.z & 0x1FFFFF);
}

int64_t WorldStreamer3D::_proxy_key(const Vector3i &p_cell) {
    return (int64_t)((uint64_t)_key(p_cell) | 0x8000000000000000ULL);
}

void WorldStreamer3D::_collect_geometry(Node *p_node, Vector<GeometryInstance3D *> &r_out) {
    GeometryInstance3D *g = Object::cast_to<GeometryInstance3D>(p_node);
    if (g) {
        r_out.push_back(g);
    }
    for (int i = 0; i < p_node->get_child_count(); i++) {
        _collect_geometry(p_node->get_child(i), r_out);
    }
}

String WorldStreamer3D::_chunk_path(const Vector3i &p_cell, bool p_proxy) const {
    return chunk_dir.path_join(vformat(p_proxy ? "%d_%d_%d_hlod.tscn" : "%d_%d_%d.tscn", p_cell.x, p_cell.y, p_cell.z));
}

// How far outside the proxy range a proxy chunk is (<= 0 means keep it). Proxies follow the primary target only.
int WorldStreamer3D::_proxy_excess(const Vector3i &p_coords) const {
    if (foci.is_empty()) {
        return 0x7FFFFFFF;
    }
    const int reach = MAX(proxy_radius, load_radius) + unload_margin;
    return _dist2(p_coords, foci[0].cell) - reach * reach;
}

// A proxy is only shown while the full chunk at the same cell is not.
void WorldStreamer3D::_refresh_proxy_visibility(const Vector3i &p_coords) {
    Chunk *p = chunks.getptr(_proxy_key(p_coords));
    if (!p || !p->node) {
        return;
    }
    const Chunk *f = chunks.getptr(_key(p_coords));
    const bool full_shown = f && f->node && f->tier != 2;
    Node3D *n3 = Object::cast_to<Node3D>(p->node);
    if (n3) {
        n3->set_visible(!full_shown);
    }
}

int WorldStreamer3D::_dist2(const Vector3i &p_a, const Vector3i &p_b) const {
    const int dx = p_a.x - p_b.x;
    const int dz = p_a.z - p_b.z;
    int d = dx * dx + dz * dz;
    if (!ignore_y) {
        const int dy = p_a.y - p_b.y;
        d += dy * dy;
    }
    return d;
}

Vector3i WorldStreamer3D::get_coords_for_point(const Vector3 &p_point) const {
    return Vector3i(
            (int)Math::floor(p_point.x / chunk_size.x),
            ignore_y ? 0 : (int)Math::floor(p_point.y / chunk_size.y),
            (int)Math::floor(p_point.z / chunk_size.z));
}

Node3D *WorldStreamer3D::_get_focus_node() const {
    if (!target_path.is_empty()) {
        return Object::cast_to<Node3D>(get_node_or_null(target_path));
    }
    Viewport *vp = get_viewport();
    return vp ? vp->get_camera_3d() : nullptr;
}

bool WorldStreamer3D::_get_focus(Vector3 &r_pos) const {
    Node3D *t = _get_focus_node();
    if (!t) {
        return false;
    }
    r_pos = t->get_global_transform().origin;
    return true;
}

// Everything that has to move when the origin shifts: the streamer (so all chunks follow), the target,
// the extra targets and the user's list. A node that already moves with another listed node is skipped.
void WorldStreamer3D::_collect_shift_roots(Vector<Node3D *> &r_roots) {
    Vector<Node3D *> cand;
    cand.push_back(this);

    Node3D *focus = _get_focus_node();
    if (focus) {
        cand.push_back(focus);
    }
    for (int i = 0; i < extra_targets.size(); i++) {
        const NodePath np = extra_targets[i];
        Node3D *t = np.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(np));
        if (t) {
            cand.push_back(t);
        }
    }
    for (int i = 0; i < origin_shift_nodes.size(); i++) {
        const NodePath np = origin_shift_nodes[i];
        Node3D *t = np.is_empty() ? nullptr : Object::cast_to<Node3D>(get_node_or_null(np));
        if (t) {
            cand.push_back(t);
        }
    }

    for (int i = 0; i < cand.size(); i++) {
        bool skip = false;
        for (int j = 0; j < cand.size() && !skip; j++) {
            if (i == j) {
                continue;
            }
            if (cand[j] == cand[i]) {
                skip = j < i; // duplicate: keep the first one
            } else if (cand[j]->is_ancestor_of(cand[i])) {
                skip = true; // already moved by its parent
            }
        }
        if (!skip) {
            r_roots.push_back(cand[i]);
        }
    }
}

void WorldStreamer3D::_shift_origin(const Vector3 &p_shift) {
    const uint64_t start_us = OS::get_singleton()->get_ticks_usec();

    Vector<Node3D *> roots;
    _collect_shift_roots(roots);
    for (int i = 0; i < roots.size(); i++) {
        Transform3D t = roots[i]->get_global_transform();
        t.origin -= p_shift;
        roots[i]->set_global_transform(t);
    }

    origin_offset += p_shift;
    origin_shift_count++;
    last_shift_ms = (float)(OS::get_singleton()->get_ticks_usec() - start_us) / 1000.0f;
    emit_signal(SNAME("origin_shifted"), p_shift);
}

// Moves the world back so the target sits near (0,0,0). The shift is a whole number of chunks, so the chunk grid
// (streamer-local space) stays exactly aligned and nothing needs to be reloaded.
void WorldStreamer3D::_check_origin_shift(bool p_force) {
    if (!p_force && origin_shift_threshold <= 0.0f) {
        return;
    }
    Vector3 p;
    if (!_get_focus(p)) {
        return;
    }
    if (!p_force) {
        // never shift more often than every couple of chunks
        const float limit = MAX(origin_shift_threshold, MAX(chunk_size.x, chunk_size.z) * 2.0f);
        float d2 = p.x * p.x + p.z * p.z;
        if (!ignore_y) {
            d2 += p.y * p.y;
        }
        if (d2 < limit * limit) {
            return;
        }
    }
    const int cx = (int)Math::round(p.x / chunk_size.x);
    const int cy = ignore_y ? 0 : (int)Math::round(p.y / chunk_size.y);
    const int cz = (int)Math::round(p.z / chunk_size.z);
    if (cx == 0 && cy == 0 && cz == 0) {
        return;
    }
    _shift_origin(Vector3((real_t)cx * chunk_size.x, (real_t)cy * chunk_size.y, (real_t)cz * chunk_size.z));
}

// How far outside every focus's keep-range a chunk is (<= 0 means keep it).
int WorldStreamer3D::_min_excess(const Vector3i &p_coords) const {
    int best = 0x7FFFFFFF;
    for (int i = 0; i < foci.size(); i++) {
        const int reach = foci[i].radius + unload_margin;
        const int e = _dist2(p_coords, foci[i].cell) - reach * reach;
        if (e < best) {
            best = e;
        }
    }
    return best;
}

// 0 = full detail, 1 = lite (no shadows), 2 = hidden. Measured to the nearest real target.
int WorldStreamer3D::_tier_for(const Vector3i &p_coords) const {
    int best = 0x7FFFFFFF;
    for (int i = 0; i < foci.size(); i++) {
        if (!foci[i].is_target) {
            continue;
        }
        const int d = _dist2(p_coords, foci[i].cell);
        if (d < best) {
            best = d;
        }
    }
    if (best <= lite_radius * lite_radius) {
        return 0;
    }
    if (best <= active_radius * active_radius) {
        return 1;
    }
    return 2;
}

void WorldStreamer3D::_collect_foci(const Vector3i &p_center, const Vector<Vector3i> &p_extra_cells) {
    foci.clear();

    Focus p;
    p.cell = p_center;
    p.radius = load_radius;
    p.primary = true;
    p.is_target = true;
    foci.push_back(p);

    for (int i = 0; i < p_extra_cells.size(); i++) {
        Focus f;
        f.cell = p_extra_cells[i];
        f.radius = MIN(extra_target_radius, load_radius);
        f.is_target = true;
        foci.push_back(f);
    }

    for (int i = 0; i < route_cells.size(); i++) {
        Focus f;
        f.cell = route_cells[i];
        f.radius = MIN(preload_radius, load_radius);
        f.is_target = false;
        foci.push_back(f);
    }
}

void WorldStreamer3D::_update_route(const Vector3 &p_world) {
    route_cells.clear();
    if (preload_path.is_empty() || preload_distance <= 0.0f) {
        return;
    }
    Path3D *path = Object::cast_to<Path3D>(get_node_or_null(preload_path));
    if (!path) {
        return;
    }
    Ref<Curve3D> curve = path->get_curve();
    if (curve.is_null() || curve->get_point_count() < 2) {
        return;
    }
    const float len = curve->get_baked_length();
    if (len < 0.01f) {
        return;
    }

    const float step = MAX(1.0f, MIN(chunk_size.x, chunk_size.z) * 0.5f);
    const int steps = MIN(256, (int)Math::ceil(preload_distance / step));
    const float start = curve->get_closest_offset(path->to_local(p_world));

    // A closed track has its last point (almost) on its first point: wrap around instead of stopping.
    const Vector3 first = curve->get_point_position(0);
    const Vector3 last = curve->get_point_position(curve->get_point_count() - 1);
    const bool looped = first.distance_to(last) < MAX(chunk_size.x, chunk_size.z);

    Vector3i prev;
    bool has_prev = false;
    for (int i = 1; i <= steps; i++) {
        float off = start + (float)i * step;
        if (off > len) {
            if (!looped) {
                break;
            }
            off = Math::fposmod(off, len);
        }
        const Vector3 point = path->to_global(curve->sample_baked(off));
        const Vector3i cell = get_coords_for_point(to_local(point));
        if (has_prev && cell == prev) {
            continue;
        }
        prev = cell;
        has_prev = true;
        route_cells.push_back(cell);
    }
}

void WorldStreamer3D::_unload_far() {
    Vector<UnloadEntry> remove;
    for (const KeyValue<int64_t, Chunk> &E : chunks) {
        if (!E.value.node) {
            continue;
        }
        const int ex = E.value.proxy ? _proxy_excess(E.value.coords) : _min_excess(E.value.coords);
        if (ex > 0) {
            UnloadEntry u;
            u.key = E.key;
            u.dist = ex;
            remove.push_back(u);
        }
    }
    remove.sort(); // farthest first

    const int count = MIN((int)remove.size(), max_unloads_per_frame);
    for (int i = 0; i < count; i++) {
        Chunk &c = chunks[remove[i].key];
        const Vector3i coords = c.coords;
        const bool was_proxy = c.proxy;
        Node *n = c.node;
        chunks.erase(remove[i].key);
        if (n->get_parent() == this) {
            remove_child(n);
        }
        n->queue_free();
        if (!was_proxy) {
            emit_signal(SNAME("chunk_unloaded"), coords);
            _refresh_proxy_visibility(coords);
        }
    }
    unload_pending = remove.size() > count;
}

void WorldStreamer3D::_rebuild_requests() {
    to_request.clear();
    request_head = 0;

    HashMap<int64_t, CellDist> found;

    for (int f = 0; f < foci.size(); f++) {
        const Focus &fo = foci[f];
        const int rad = fo.radius;
        const int r2 = rad * rad;
        const int y_range = ignore_y ? 0 : rad;

        for (int x = -rad; x <= rad; x++) {
            for (int y = -y_range; y <= y_range; y++) {
                for (int z = -rad; z <= rad; z++) {
                    const Vector3i cell = fo.cell + Vector3i(x, y, z);
                    const int d = _dist2(cell, fo.cell);
                    if (d > r2) {
                        continue;
                    }
                    const int64_t k = _key(cell);
                    if (chunks.has(k) || missing.has(k)) {
                        continue;
                    }
                    float score = (float)d;
                    if (fo.primary) {
                        score -= forward_bias * (heading.x * x + heading.z * z);
                    }
                    CellDist *existing = found.getptr(k);
                    if (!existing) {
                        CellDist cd;
                        cd.dist = score;
                        cd.cell = cell;
                        found.insert(k, cd);
                    } else if (score < existing->dist) {
                        existing->dist = score;
                    }
                }
            }
        }
    }

    // Merged HLOD proxies in a wider ring around the primary target (full chunks load on top of them).
    if (proxy_radius > load_radius && !foci.is_empty()) {
        const Focus &pf = foci[0];
        const int pr2 = proxy_radius * proxy_radius;
        const int py_range = ignore_y ? 0 : proxy_radius;
        for (int x = -proxy_radius; x <= proxy_radius; x++) {
            for (int y = -py_range; y <= py_range; y++) {
                for (int z = -proxy_radius; z <= proxy_radius; z++) {
                    const Vector3i cell = pf.cell + Vector3i(x, y, z);
                    const int d = _dist2(cell, pf.cell);
                    if (d > pr2) {
                        continue;
                    }
                    const int64_t k = _proxy_key(cell);
                    if (chunks.has(k) || missing.has(k)) {
                        continue;
                    }
                    const float score = (float)d + 0.5f - forward_bias * (heading.x * x + heading.z * z);
                    CellDist *existing = found.getptr(k);
                    if (!existing) {
                        CellDist cd;
                        cd.dist = score;
                        cd.cell = cell;
                        cd.proxy = true;
                        found.insert(k, cd);
                    } else if (score < existing->dist) {
                        existing->dist = score;
                    }
                }
            }
        }
    }

    Vector<CellDist> sorted;
    for (const KeyValue<int64_t, CellDist> &E : found) {
        sorted.push_back(E.value);
    }
    sorted.sort(); // nearest first
    for (int i = 0; i < sorted.size(); i++) {
        to_request.push_back(sorted[i]);
    }
}

void WorldStreamer3D::_issue_requests() {
    if (chunk_dir.is_empty()) {
        return;
    }
    int lookups = 0;
    while (request_head < to_request.size() && pending_count < max_requests_in_flight && lookups < 32) {
        const CellDist req = to_request[request_head++];
        const Vector3i cell = req.cell;
        const int64_t k = req.proxy ? _proxy_key(cell) : _key(cell);
        if (chunks.has(k) || missing.has(k)) {
            continue;
        }
        lookups++;
        const String path = _chunk_path(cell, req.proxy);
        if (!ResourceLoader::exists(path, "PackedScene")) {
            missing.insert(k);
            continue;
        }
        if (ResourceLoader::load_threaded_request(path, "PackedScene") != OK) {
            missing.insert(k);
            continue;
        }
        Chunk c;
        c.coords = cell;
        c.path = path;
        c.proxy = req.proxy;
        chunks.insert(k, c);
        pending_count++;
    }
}

void WorldStreamer3D::_poll_pending() {
    if (pending_count <= 0) {
        return;
    }

    // Finished loads, nearest to the primary target first, so the time budget goes to what matters most.
    Vector<CellDist> finished;
    for (const KeyValue<int64_t, Chunk> &E : chunks) {
        if (E.value.node) {
            continue;
        }
        if (ResourceLoader::load_threaded_get_status(E.value.path) != ResourceLoader::THREAD_LOAD_IN_PROGRESS) {
            CellDist r;
            r.cell = E.value.coords;
            r.proxy = E.value.proxy;
            r.dist = (foci.is_empty() ? 0.0f : (float)_dist2(r.cell, foci[0].cell)) + (r.proxy ? 0.5f : 0.0f);
            finished.push_back(r);
        }
    }
    finished.sort();

    int done = 0;
    const uint64_t start_us = OS::get_singleton()->get_ticks_usec();
    const uint64_t budget_us = (uint64_t)(instantiate_budget_ms * 1000.0f);

    for (int i = 0; i < finished.size(); i++) {
        const int64_t k = finished[i].proxy ? _proxy_key(finished[i].cell) : _key(finished[i].cell);
        Chunk &c = chunks[k];

        if (ResourceLoader::load_threaded_get_status(c.path) != ResourceLoader::THREAD_LOAD_LOADED) {
            pending_count--;
            missing.insert(k);
            chunks.erase(k);
            continue;
        }

        // Every focus moved away while this was loading: drop it.
        if ((c.proxy ? _proxy_excess(c.coords) : _min_excess(c.coords)) > 0) {
            ResourceLoader::load_threaded_get(c.path);
            pending_count--;
            chunks.erase(k);
            continue;
        }

        if (done >= max_instantiations_per_frame) {
            continue; // finished, will be instantiated on a later frame
        }
        if (done > 0 && OS::get_singleton()->get_ticks_usec() - start_us > budget_us) {
            continue; // time budget used up, keep the frame smooth
        }
        done++;

        const Vector3i coords = c.coords;
        Ref<PackedScene> ps = ResourceLoader::load_threaded_get(c.path);
        pending_count--;

        const uint64_t inst_start_us = OS::get_singleton()->get_ticks_usec();
        Node *n = ps.is_valid() ? ps->instantiate() : nullptr;
        if (!n) {
            missing.insert(k);
            chunks.erase(k);
            continue;
        }
        n->set_name(vformat(c.proxy ? "%d_%d_%d_hlod" : "%d_%d_%d", coords.x, coords.y, coords.z));
        add_child(n);
        c.node = n;
        if (!c.proxy) {
            _set_chunk_tier(c, _tier_for(coords), false);
        }
        last_instantiate_ms = (float)(OS::get_singleton()->get_ticks_usec() - inst_start_us) / 1000.0f;
        slowest_instantiate_ms = MAX(slowest_instantiate_ms, last_instantiate_ms);
        if (!c.proxy) {
            emit_signal(SNAME("chunk_loaded"), coords, n);
        }
        _refresh_proxy_visibility(coords);
    }
}

void WorldStreamer3D::_clear_all() {
    Vector<int64_t> keys;
    for (const KeyValue<int64_t, Chunk> &E : chunks) {
        keys.push_back(E.key);
    }
    for (int i = 0; i < keys.size(); i++) {
        Chunk &c = chunks[keys[i]];
        const Vector3i coords = c.coords;
        const bool was_proxy = c.proxy;
        Node *n = c.node;
        if (n) {
            if (n->get_parent() == this) {
                remove_child(n);
            }
            n->queue_free();
        } else {
            ResourceLoader::load_threaded_get(c.path); // consume the pending request
        }
        chunks.erase(keys[i]);
        if (n && !was_proxy) {
            emit_signal(SNAME("chunk_unloaded"), coords);
        }
    }
    pending_count = 0;
    to_request.clear();
    request_head = 0;
    foci.clear();
    last_extra_cells.clear();
    route_cells.clear();
    has_last_cell = false;
    unload_pending = false;
    area_is_ready = false;
}

void WorldStreamer3D::_apply_lite(Chunk &r_chunk, bool p_lite) {
    if (!r_chunk.node) {
        return;
    }
    if (p_lite) {
        r_chunk.shadow_backup.clear();
        Vector<GeometryInstance3D *> geo;
        _collect_geometry(r_chunk.node, geo);
        for (int i = 0; i < geo.size(); i++) {
            ShadowEntry e;
            e.id = geo[i]->get_instance_id();
            e.original = (int)geo[i]->get_cast_shadows_setting();
            r_chunk.shadow_backup.push_back(e);
            geo[i]->set_cast_shadows_setting(GeometryInstance3D::SHADOW_CASTING_SETTING_OFF);
        }
    } else {
        for (int i = 0; i < r_chunk.shadow_backup.size(); i++) {
            Object *o = ObjectDB::get_instance(r_chunk.shadow_backup[i].id);
            GeometryInstance3D *g = Object::cast_to<GeometryInstance3D>(o);
            if (g) {
                g->set_cast_shadows_setting((GeometryInstance3D::ShadowCastingSetting)r_chunk.shadow_backup[i].original);
            }
        }
        r_chunk.shadow_backup.clear();
    }
}

void WorldStreamer3D::_set_chunk_tier(Chunk &r_chunk, int p_tier, bool p_emit) {
    if (!r_chunk.node || r_chunk.tier == p_tier) {
        return;
    }
    const int old_tier = r_chunk.tier;
    r_chunk.tier = p_tier;

    const bool was_hidden = old_tier == 2;
    const bool now_hidden = p_tier == 2;
    if (was_hidden != now_hidden) {
        Node3D *n3 = Object::cast_to<Node3D>(r_chunk.node);
        if (n3) {
            n3->set_visible(!now_hidden);
        }
        r_chunk.node->set_process_mode(now_hidden ? Node::PROCESS_MODE_DISABLED : Node::PROCESS_MODE_INHERIT);
        if (p_emit) {
            emit_signal(SNAME("chunk_activity_changed"), r_chunk.coords, !now_hidden);
        }
    }

    const bool was_lite = old_tier >= 1;
    const bool now_lite = p_tier >= 1;
    if (was_lite != now_lite) {
        _apply_lite(r_chunk, now_lite);
        if (p_emit) {
            emit_signal(SNAME("chunk_lod_changed"), r_chunk.coords, now_lite);
        }
    }
}

void WorldStreamer3D::_update_tiers() {
    for (KeyValue<int64_t, Chunk> &E : chunks) {
        if (E.value.node && !E.value.proxy) {
            _set_chunk_tier(E.value, _tier_for(E.value.coords), true);
        }
    }
    for (KeyValue<int64_t, Chunk> &E : chunks) {
        if (E.value.node && E.value.proxy) {
            _refresh_proxy_visibility(E.value.coords);
        }
    }
}

void WorldStreamer3D::_update() {
    Vector3 world;
    if (!_get_focus(world)) {
        return;
    }
    const Vector3 local = to_local(world);
    const Vector3i center = get_coords_for_point(local);

    if (has_last_focus) {
        Vector3 d = local - last_focus;
        d.y = 0.0f;
        if (d.length_squared() > 0.0001f) {
            const Vector3 h = heading.lerp(d.normalized(), 0.15f);
            heading = h.length_squared() > 0.0001f ? h.normalized() : d.normalized();
        }
    }
    last_focus = local;
    has_last_focus = true;

    // Cells of the extra targets (AI cars etc.)
    Vector<Vector3i> extra_cells;
    for (int i = 0; i < extra_targets.size(); i++) {
        const NodePath np = extra_targets[i];
        if (np.is_empty()) {
            continue;
        }
        Node3D *t = Object::cast_to<Node3D>(get_node_or_null(np));
        if (t) {
            extra_cells.push_back(get_coords_for_point(to_local(t->get_global_transform().origin)));
        }
    }
    bool extras_changed = extra_cells.size() != last_extra_cells.size();
    if (!extras_changed) {
        for (int i = 0; i < extra_cells.size(); i++) {
            if (extra_cells[i] != last_extra_cells[i]) {
                extras_changed = true;
                break;
            }
        }
    }

    const bool primary_changed = dirty || !has_last_cell || center != last_cell;
    if (primary_changed || extras_changed) {
        last_cell = center;
        has_last_cell = true;
        dirty = false;
        last_extra_cells = extra_cells;
        unload_pending = true;
        if (primary_changed) {
            _update_route(world);
        }
        _collect_foci(center, extra_cells);
        _rebuild_requests();
        _update_tiers();
    }
    if (unload_pending) {
        _unload_far();
    }
    _issue_requests();
    _poll_pending();

    const bool ready = is_area_ready(ready_radius);
    if (ready != area_is_ready) {
        area_is_ready = ready;
        if (ready) {
            emit_signal(SNAME("area_ready"));
        }
    }
}

void WorldStreamer3D::_notification(int p_what) {
    switch (p_what) {
        case NOTIFICATION_READY: {
            if (Engine::get_singleton()->is_editor_hint()) {
                return;
            }
            set_process_internal(true);
            set_physics_process_internal(true);
        } break;

        case NOTIFICATION_INTERNAL_PHYSICS_PROCESS: {
            _check_origin_shift(false); // before the physics step, so bodies are moved cleanly
        } break;

        case NOTIFICATION_INTERNAL_PROCESS: {
            _update();
        } break;
    }
}

void WorldStreamer3D::set_chunk_size(const Vector3 &p_size) {
    chunk_size = Vector3(MAX(p_size.x, 1.0f), MAX(p_size.y, 1.0f), MAX(p_size.z, 1.0f));
    dirty = true;
}
Vector3 WorldStreamer3D::get_chunk_size() const { return chunk_size; }

void WorldStreamer3D::set_load_radius(int p_radius) {
    load_radius = CLAMP(p_radius, 1, 64);
    dirty = true;
}
int WorldStreamer3D::get_load_radius() const { return load_radius; }

void WorldStreamer3D::set_unload_margin(int p_margin) {
    unload_margin = CLAMP(p_margin, 0, 16);
    dirty = true;
}
int WorldStreamer3D::get_unload_margin() const { return unload_margin; }

void WorldStreamer3D::set_ignore_y(bool p_ignore) {
    ignore_y = p_ignore;
    dirty = true;
}
bool WorldStreamer3D::get_ignore_y() const { return ignore_y; }

void WorldStreamer3D::set_chunk_dir(const String &p_dir) {
    if (p_dir == chunk_dir) {
        return;
    }
    _clear_all(); // old chunks belong to the old folder
    chunk_dir = p_dir;
    missing.clear();
    dirty = true;
}
String WorldStreamer3D::get_chunk_dir() const { return chunk_dir; }

void WorldStreamer3D::set_target(const NodePath &p_path) { target_path = p_path; }
NodePath WorldStreamer3D::get_target() const { return target_path; }

void WorldStreamer3D::set_max_requests_in_flight(int p_count) { max_requests_in_flight = CLAMP(p_count, 1, 16); }
int WorldStreamer3D::get_max_requests_in_flight() const { return max_requests_in_flight; }

void WorldStreamer3D::set_max_instantiations_per_frame(int p_count) { max_instantiations_per_frame = CLAMP(p_count, 1, 8); }
int WorldStreamer3D::get_max_instantiations_per_frame() const { return max_instantiations_per_frame; }

void WorldStreamer3D::set_active_radius(int p_radius) {
    active_radius = CLAMP(p_radius, 1, 64);
    dirty = true;
}
int WorldStreamer3D::get_active_radius() const { return active_radius; }

void WorldStreamer3D::set_proxy_radius(int p_radius) {
    proxy_radius = CLAMP(p_radius, 0, 64);
    dirty = true;
}
int WorldStreamer3D::get_proxy_radius() const { return proxy_radius; }

void WorldStreamer3D::set_lite_radius(int p_radius) {
    lite_radius = CLAMP(p_radius, 1, 64);
    dirty = true;
}
int WorldStreamer3D::get_lite_radius() const { return lite_radius; }

void WorldStreamer3D::set_forward_bias(float p_bias) { forward_bias = CLAMP(p_bias, 0.0f, 4.0f); }
float WorldStreamer3D::get_forward_bias() const { return forward_bias; }

void WorldStreamer3D::set_max_unloads_per_frame(int p_count) { max_unloads_per_frame = CLAMP(p_count, 1, 8); }
int WorldStreamer3D::get_max_unloads_per_frame() const { return max_unloads_per_frame; }

void WorldStreamer3D::set_instantiate_budget_ms(float p_ms) { instantiate_budget_ms = CLAMP(p_ms, 0.5f, 16.0f); }
float WorldStreamer3D::get_instantiate_budget_ms() const { return instantiate_budget_ms; }

void WorldStreamer3D::set_ready_radius(int p_radius) { ready_radius = CLAMP(p_radius, 0, 16); }
int WorldStreamer3D::get_ready_radius() const { return ready_radius; }

void WorldStreamer3D::set_origin_shift_threshold(float p_meters) { origin_shift_threshold = p_meters <= 0.0f ? 0.0f : CLAMP(p_meters, 100.0f, 100000.0f); }
float WorldStreamer3D::get_origin_shift_threshold() const { return origin_shift_threshold; }

void WorldStreamer3D::set_origin_shift_nodes(const Array &p_nodes) { origin_shift_nodes = p_nodes; }
Array WorldStreamer3D::get_origin_shift_nodes() const { return origin_shift_nodes; }

// Total distance the world has been moved back. true position = global position + this offset.
Vector3 WorldStreamer3D::get_origin_offset() const { return origin_offset; }

// Position in the unshifted world (use it for save data, the minimap, race records...).
Vector3 WorldStreamer3D::get_true_position(const Vector3 &p_global) const { return to_local(p_global); }
Vector3 WorldStreamer3D::get_global_from_true(const Vector3 &p_true) const { return to_global(p_true); }

// Recentre on the target right now (e.g. after a teleport or respawn far away), ignoring the threshold.
void WorldStreamer3D::shift_origin_now() { _check_origin_shift(true); }

void WorldStreamer3D::set_extra_targets(const Array &p_targets) {
    extra_targets = p_targets;
    last_extra_cells.clear();
    dirty = true;
}
Array WorldStreamer3D::get_extra_targets() const { return extra_targets; }

void WorldStreamer3D::set_extra_target_radius(int p_radius) {
    extra_target_radius = CLAMP(p_radius, 1, 16);
    dirty = true;
}
int WorldStreamer3D::get_extra_target_radius() const { return extra_target_radius; }

void WorldStreamer3D::set_preload_path(const NodePath &p_path) {
    preload_path = p_path;
    dirty = true;
}
NodePath WorldStreamer3D::get_preload_path() const { return preload_path; }

void WorldStreamer3D::set_preload_distance(float p_distance) {
    preload_distance = CLAMP(p_distance, 0.0f, 2000.0f);
    dirty = true;
}
float WorldStreamer3D::get_preload_distance() const { return preload_distance; }

void WorldStreamer3D::set_preload_radius(int p_radius) {
    preload_radius = CLAMP(p_radius, 0, 4);
    dirty = true;
}
int WorldStreamer3D::get_preload_radius() const { return preload_radius; }

Node *WorldStreamer3D::get_chunk(const Vector3i &p_coords) const {
    const Chunk *c = chunks.getptr(_key(p_coords));
    return c ? c->node : nullptr;
}

bool WorldStreamer3D::is_chunk_loaded(const Vector3i &p_coords) const {
    return get_chunk(p_coords) != nullptr;
}

bool WorldStreamer3D::is_chunk_active(const Vector3i &p_coords) const {
    const Chunk *c = chunks.getptr(_key(p_coords));
    return c && c->node && c->tier != 2;
}

bool WorldStreamer3D::is_area_ready(int p_radius) const {
    if (!has_last_cell) {
        return false;
    }
    if (chunk_dir.is_empty()) {
        return true; // nothing to stream, never block the player
    }
    const int r = CLAMP(p_radius, 0, load_radius);
    const int r2 = r * r;
    const int y_range = ignore_y ? 0 : r;
    for (int x = -r; x <= r; x++) {
        for (int y = -y_range; y <= y_range; y++) {
            for (int z = -r; z <= r; z++) {
                const Vector3i cell = last_cell + Vector3i(x, y, z);
                if (_dist2(cell, last_cell) > r2) {
                    continue;
                }
                const int64_t k = _key(cell);
                if (missing.has(k)) {
                    continue; // no chunk file here, nothing to wait for
                }
                const Chunk *c = chunks.getptr(k);
                if (!c || !c->node) {
                    return false;
                }
            }
        }
    }
    return true;
}

float WorldStreamer3D::get_load_progress() const {
    if (!has_last_cell) {
        return 0.0f;
    }
    if (chunk_dir.is_empty()) {
        return 1.0f;
    }
    const int r2 = load_radius * load_radius;
    const int y_range = ignore_y ? 0 : load_radius;
    int total = 0;
    int done = 0;
    for (int x = -load_radius; x <= load_radius; x++) {
        for (int y = -y_range; y <= y_range; y++) {
            for (int z = -load_radius; z <= load_radius; z++) {
                const Vector3i cell = last_cell + Vector3i(x, y, z);
                if (_dist2(cell, last_cell) > r2) {
                    continue;
                }
                total++;
                const int64_t k = _key(cell);
                if (missing.has(k)) {
                    done++;
                    continue;
                }
                const Chunk *c = chunks.getptr(k);
                if (c && c->node) {
                    done++;
                }
            }
        }
    }
    return total > 0 ? (float)done / (float)total : 1.0f;
}

Dictionary WorldStreamer3D::get_debug_stats() const {
    int loaded = 0;
    int hidden = 0;
    int lite = 0;
    int proxies = 0;
    for (const KeyValue<int64_t, Chunk> &E : chunks) {
        if (E.value.proxy) {
            if (E.value.node) {
                proxies++;
            }
            continue;
        }
        if (E.value.node) {
            loaded++;
            if (E.value.tier == 2) {
                hidden++;
            } else if (E.value.tier == 1) {
                lite++;
            }
        }
    }
    Dictionary d;
    d["loaded"] = loaded;
    d["visible"] = loaded - hidden;
    d["lite"] = lite;
    d["hidden"] = hidden;
    d["proxies"] = proxies;
    d["pending"] = pending_count;
    d["queued"] = MAX(0, (int)to_request.size() - request_head);
    d["missing_cells"] = (int)missing.size();
    d["foci"] = (int)foci.size();
    d["last_instantiate_ms"] = last_instantiate_ms;
    d["slowest_instantiate_ms"] = slowest_instantiate_ms;
    d["load_progress"] = get_load_progress();
    d["area_ready"] = area_is_ready;
    d["origin_offset"] = origin_offset;
    d["origin_shifts"] = origin_shift_count;
    d["last_shift_ms"] = last_shift_ms;
    return d;
}

void WorldStreamer3D::reset_debug_stats() {
    last_instantiate_ms = 0.0f;
    slowest_instantiate_ms = 0.0f;
}

int WorldStreamer3D::get_loaded_chunk_count() const {
    int n = 0;
    for (const KeyValue<int64_t, Chunk> &E : chunks) {
        if (E.value.node && !E.value.proxy) {
            n++;
        }
    }
    return n;
}
int WorldStreamer3D::get_pending_chunk_count() const { return pending_count; }

void WorldStreamer3D::refresh() {
    missing.clear();
    dirty = true;
}

void WorldStreamer3D::_bind_methods() {
    ClassDB::bind_method(D_METHOD("set_chunk_size", "size"), &WorldStreamer3D::set_chunk_size);
    ClassDB::bind_method(D_METHOD("get_chunk_size"), &WorldStreamer3D::get_chunk_size);
    ClassDB::bind_method(D_METHOD("set_load_radius", "radius"), &WorldStreamer3D::set_load_radius);
    ClassDB::bind_method(D_METHOD("get_load_radius"), &WorldStreamer3D::get_load_radius);
    ClassDB::bind_method(D_METHOD("set_unload_margin", "margin"), &WorldStreamer3D::set_unload_margin);
    ClassDB::bind_method(D_METHOD("get_unload_margin"), &WorldStreamer3D::get_unload_margin);
    ClassDB::bind_method(D_METHOD("set_ignore_y", "ignore"), &WorldStreamer3D::set_ignore_y);
    ClassDB::bind_method(D_METHOD("get_ignore_y"), &WorldStreamer3D::get_ignore_y);
    ClassDB::bind_method(D_METHOD("set_chunk_dir", "dir"), &WorldStreamer3D::set_chunk_dir);
    ClassDB::bind_method(D_METHOD("get_chunk_dir"), &WorldStreamer3D::get_chunk_dir);
    ClassDB::bind_method(D_METHOD("set_target", "path"), &WorldStreamer3D::set_target);
    ClassDB::bind_method(D_METHOD("get_target"), &WorldStreamer3D::get_target);
    ClassDB::bind_method(D_METHOD("set_max_requests_in_flight", "count"), &WorldStreamer3D::set_max_requests_in_flight);
    ClassDB::bind_method(D_METHOD("get_max_requests_in_flight"), &WorldStreamer3D::get_max_requests_in_flight);
    ClassDB::bind_method(D_METHOD("set_max_instantiations_per_frame", "count"), &WorldStreamer3D::set_max_instantiations_per_frame);
    ClassDB::bind_method(D_METHOD("get_max_instantiations_per_frame"), &WorldStreamer3D::get_max_instantiations_per_frame);

    ClassDB::bind_method(D_METHOD("set_active_radius", "radius"), &WorldStreamer3D::set_active_radius);
    ClassDB::bind_method(D_METHOD("get_active_radius"), &WorldStreamer3D::get_active_radius);
    ClassDB::bind_method(D_METHOD("set_proxy_radius", "radius"), &WorldStreamer3D::set_proxy_radius);
    ClassDB::bind_method(D_METHOD("get_proxy_radius"), &WorldStreamer3D::get_proxy_radius);
    ClassDB::bind_method(D_METHOD("set_lite_radius", "radius"), &WorldStreamer3D::set_lite_radius);
    ClassDB::bind_method(D_METHOD("get_lite_radius"), &WorldStreamer3D::get_lite_radius);
    ClassDB::bind_method(D_METHOD("set_forward_bias", "bias"), &WorldStreamer3D::set_forward_bias);
    ClassDB::bind_method(D_METHOD("get_forward_bias"), &WorldStreamer3D::get_forward_bias);
    ClassDB::bind_method(D_METHOD("set_max_unloads_per_frame", "count"), &WorldStreamer3D::set_max_unloads_per_frame);
    ClassDB::bind_method(D_METHOD("get_max_unloads_per_frame"), &WorldStreamer3D::get_max_unloads_per_frame);
    ClassDB::bind_method(D_METHOD("set_instantiate_budget_ms", "ms"), &WorldStreamer3D::set_instantiate_budget_ms);
    ClassDB::bind_method(D_METHOD("get_instantiate_budget_ms"), &WorldStreamer3D::get_instantiate_budget_ms);
    ClassDB::bind_method(D_METHOD("set_ready_radius", "radius"), &WorldStreamer3D::set_ready_radius);
    ClassDB::bind_method(D_METHOD("get_ready_radius"), &WorldStreamer3D::get_ready_radius);
    ClassDB::bind_method(D_METHOD("set_origin_shift_threshold", "meters"), &WorldStreamer3D::set_origin_shift_threshold);
    ClassDB::bind_method(D_METHOD("get_origin_shift_threshold"), &WorldStreamer3D::get_origin_shift_threshold);
    ClassDB::bind_method(D_METHOD("set_origin_shift_nodes", "nodes"), &WorldStreamer3D::set_origin_shift_nodes);
    ClassDB::bind_method(D_METHOD("get_origin_shift_nodes"), &WorldStreamer3D::get_origin_shift_nodes);
    ClassDB::bind_method(D_METHOD("get_origin_offset"), &WorldStreamer3D::get_origin_offset);
    ClassDB::bind_method(D_METHOD("get_true_position", "global_point"), &WorldStreamer3D::get_true_position);
    ClassDB::bind_method(D_METHOD("get_global_from_true", "true_point"), &WorldStreamer3D::get_global_from_true);
    ClassDB::bind_method(D_METHOD("shift_origin_now"), &WorldStreamer3D::shift_origin_now);

    ClassDB::bind_method(D_METHOD("set_extra_targets", "targets"), &WorldStreamer3D::set_extra_targets);
    ClassDB::bind_method(D_METHOD("get_extra_targets"), &WorldStreamer3D::get_extra_targets);
    ClassDB::bind_method(D_METHOD("set_extra_target_radius", "radius"), &WorldStreamer3D::set_extra_target_radius);
    ClassDB::bind_method(D_METHOD("get_extra_target_radius"), &WorldStreamer3D::get_extra_target_radius);
    ClassDB::bind_method(D_METHOD("set_preload_path", "path"), &WorldStreamer3D::set_preload_path);
    ClassDB::bind_method(D_METHOD("get_preload_path"), &WorldStreamer3D::get_preload_path);
    ClassDB::bind_method(D_METHOD("set_preload_distance", "distance"), &WorldStreamer3D::set_preload_distance);
    ClassDB::bind_method(D_METHOD("get_preload_distance"), &WorldStreamer3D::get_preload_distance);
    ClassDB::bind_method(D_METHOD("set_preload_radius", "radius"), &WorldStreamer3D::set_preload_radius);
    ClassDB::bind_method(D_METHOD("get_preload_radius"), &WorldStreamer3D::get_preload_radius);

    ClassDB::bind_method(D_METHOD("get_coords_for_point", "point"), &WorldStreamer3D::get_coords_for_point);
    ClassDB::bind_method(D_METHOD("get_chunk", "coords"), &WorldStreamer3D::get_chunk);
    ClassDB::bind_method(D_METHOD("is_chunk_loaded", "coords"), &WorldStreamer3D::is_chunk_loaded);
    ClassDB::bind_method(D_METHOD("is_chunk_active", "coords"), &WorldStreamer3D::is_chunk_active);
    ClassDB::bind_method(D_METHOD("is_area_ready", "radius"), &WorldStreamer3D::is_area_ready);
    ClassDB::bind_method(D_METHOD("get_load_progress"), &WorldStreamer3D::get_load_progress);
    ClassDB::bind_method(D_METHOD("get_debug_stats"), &WorldStreamer3D::get_debug_stats);
    ClassDB::bind_method(D_METHOD("reset_debug_stats"), &WorldStreamer3D::reset_debug_stats);
    ClassDB::bind_method(D_METHOD("get_loaded_chunk_count"), &WorldStreamer3D::get_loaded_chunk_count);
    ClassDB::bind_method(D_METHOD("get_pending_chunk_count"), &WorldStreamer3D::get_pending_chunk_count);
    ClassDB::bind_method(D_METHOD("refresh"), &WorldStreamer3D::refresh);

    ADD_PROPERTY(PropertyInfo(Variant::VECTOR3, "chunk_size", PROPERTY_HINT_NONE, "suffix:m"), "set_chunk_size", "get_chunk_size");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "load_radius", PROPERTY_HINT_RANGE, "1,64,1"), "set_load_radius", "get_load_radius");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "unload_margin", PROPERTY_HINT_RANGE, "0,16,1"), "set_unload_margin", "get_unload_margin");
    ADD_PROPERTY(PropertyInfo(Variant::BOOL, "ignore_y"), "set_ignore_y", "get_ignore_y");
    ADD_PROPERTY(PropertyInfo(Variant::STRING, "chunk_dir", PROPERTY_HINT_DIR), "set_chunk_dir", "get_chunk_dir");
    ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "target", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Node3D"), "set_target", "get_target");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "max_requests_in_flight", PROPERTY_HINT_RANGE, "1,16,1"), "set_max_requests_in_flight", "get_max_requests_in_flight");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "max_instantiations_per_frame", PROPERTY_HINT_RANGE, "1,8,1"), "set_max_instantiations_per_frame", "get_max_instantiations_per_frame");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "active_radius", PROPERTY_HINT_RANGE, "1,64,1"), "set_active_radius", "get_active_radius");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "proxy_radius", PROPERTY_HINT_RANGE, "0,64,1"), "set_proxy_radius", "get_proxy_radius");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "lite_radius", PROPERTY_HINT_RANGE, "1,64,1"), "set_lite_radius", "get_lite_radius");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "forward_bias", PROPERTY_HINT_RANGE, "0,4,0.1"), "set_forward_bias", "get_forward_bias");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "max_unloads_per_frame", PROPERTY_HINT_RANGE, "1,8,1"), "set_max_unloads_per_frame", "get_max_unloads_per_frame");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "instantiate_budget_ms", PROPERTY_HINT_RANGE, "0.5,16,0.5,suffix:ms"), "set_instantiate_budget_ms", "get_instantiate_budget_ms");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "ready_radius", PROPERTY_HINT_RANGE, "0,16,1"), "set_ready_radius", "get_ready_radius");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "origin_shift_threshold", PROPERTY_HINT_RANGE, "0,100000,100,suffix:m"), "set_origin_shift_threshold", "get_origin_shift_threshold");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "origin_shift_nodes", PROPERTY_HINT_TYPE_STRING, itos(Variant::NODE_PATH) + ":"), "set_origin_shift_nodes", "get_origin_shift_nodes");
    ADD_PROPERTY(PropertyInfo(Variant::ARRAY, "extra_targets", PROPERTY_HINT_TYPE_STRING, itos(Variant::NODE_PATH) + ":"), "set_extra_targets", "get_extra_targets");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "extra_target_radius", PROPERTY_HINT_RANGE, "1,16,1"), "set_extra_target_radius", "get_extra_target_radius");
    ADD_PROPERTY(PropertyInfo(Variant::NODE_PATH, "preload_path", PROPERTY_HINT_NODE_PATH_VALID_TYPES, "Path3D"), "set_preload_path", "get_preload_path");
    ADD_PROPERTY(PropertyInfo(Variant::FLOAT, "preload_distance", PROPERTY_HINT_RANGE, "0,2000,10,suffix:m"), "set_preload_distance", "get_preload_distance");
    ADD_PROPERTY(PropertyInfo(Variant::INT, "preload_radius", PROPERTY_HINT_RANGE, "0,4,1"), "set_preload_radius", "get_preload_radius");

    ADD_SIGNAL(MethodInfo("chunk_loaded", PropertyInfo(Variant::VECTOR3I, "coords"), PropertyInfo(Variant::OBJECT, "chunk", PROPERTY_HINT_RESOURCE_TYPE, "Node")));
    ADD_SIGNAL(MethodInfo("chunk_unloaded", PropertyInfo(Variant::VECTOR3I, "coords")));
    ADD_SIGNAL(MethodInfo("chunk_activity_changed", PropertyInfo(Variant::VECTOR3I, "coords"), PropertyInfo(Variant::BOOL, "active")));
    ADD_SIGNAL(MethodInfo("chunk_lod_changed", PropertyInfo(Variant::VECTOR3I, "coords"), PropertyInfo(Variant::BOOL, "lite")));
    ADD_SIGNAL(MethodInfo("area_ready"));
    ADD_SIGNAL(MethodInfo("origin_shifted", PropertyInfo(Variant::VECTOR3, "shift")));
}
