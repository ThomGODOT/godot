/**************************************************************************/
/*  flecs_world.cpp                                                       */
/**************************************************************************/
/*                         This file is part of:                          */
/*                             GODOT ENGINE                               */
/*                        https://godotengine.org                         */
/**************************************************************************/
/* Copyright (c) 2014-present Godot Engine contributors (see AUTHORS.md). */
/* Copyright (c) 2007-2014 Juan Linietsky, Ariel Manzur.                  */
/*                                                                        */
/* Permission is hereby granted, free of charge, to any person obtaining  */
/* a copy of this software and associated documentation files (the        */
/* "Software"), to deal in the Software without restriction, including    */
/* without limitation the rights to use, copy, modify, merge, publish,    */
/* distribute, sublicense, and/or sell copies of the Software, and to     */
/* permit persons to whom the Software is furnished to do so, subject to  */
/* the following conditions:                                              */
/*                                                                        */
/* The above copyright notice and this permission notice shall be         */
/* included in all copies or substantial portions of the Software.        */
/*                                                                        */
/* THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND,        */
/* EXPRESS OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF     */
/* MERCHANTABILITY, FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. */
/* IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY   */
/* CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT,   */
/* TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE       */
/* SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.                 */
/**************************************************************************/

#include "flecs_world.h"

#include "core/object/class_db.h"

void FlecsWorld::_bind_methods() {
	ClassDB::bind_method(D_METHOD("create_entity", "name"), &FlecsWorld::create_entity);
	ClassDB::bind_method(D_METHOD("destroy_entity", "entity_id"), &FlecsWorld::destroy_entity);
	ClassDB::bind_method(D_METHOD("add_tag", "entity_id", "tag_name"), &FlecsWorld::add_tag);
	ClassDB::bind_method(D_METHOD("remove_tag", "entity_id", "tag_name"), &FlecsWorld::remove_tag);
	ClassDB::bind_method(D_METHOD("has_tag", "entity_id", "tag_name"), &FlecsWorld::has_tag);
	ClassDB::bind_method(D_METHOD("get_entities_with_tag", "tag_name"), &FlecsWorld::get_entities_with_tag);
	ClassDB::bind_method(D_METHOD("progress", "delta"), &FlecsWorld::progress);
	ClassDB::bind_method(D_METHOD("get_entity_count"), &FlecsWorld::get_entity_count);
}

int64_t FlecsWorld::create_entity(String p_name) {
	const CharString name_utf8 = p_name.utf8();
	flecs::entity entity = ecs_world.entity(name_utf8.get_data());
	return static_cast<int64_t>(entity.id());
}

void FlecsWorld::destroy_entity(int64_t p_entity_id) {
	ERR_FAIL_COND_MSG(p_entity_id <= 0, "Entity ID must be a positive integer.");
	flecs::entity entity = ecs_world.entity(static_cast<flecs::entity_t>(p_entity_id));
	ERR_FAIL_COND_MSG(!entity.is_alive(), "Entity ID is not alive.");
	entity.destruct();
}

void FlecsWorld::add_tag(int64_t p_entity_id, String p_tag_name) {
	ERR_FAIL_COND_MSG(p_entity_id <= 0, "Entity ID must be a positive integer.");
	ERR_FAIL_COND_MSG(p_tag_name.is_empty(), "Tag name must not be empty.");

	flecs::entity entity = ecs_world.entity(static_cast<flecs::entity_t>(p_entity_id));
	ERR_FAIL_COND_MSG(!entity.is_alive(), "Entity ID is not alive.");

	const CharString tag_name_utf8 = p_tag_name.utf8();
	flecs::entity tag = ecs_world.entity(tag_name_utf8.get_data());
	ERR_FAIL_COND_MSG(!tag.is_alive(), "Unable to create or find tag.");
	ecs_add_id(ecs_world.c_ptr(), entity.id(), tag.id());
}

void FlecsWorld::remove_tag(int64_t p_entity_id, String p_tag_name) {
	ERR_FAIL_COND_MSG(p_entity_id <= 0, "Entity ID must be a positive integer.");
	ERR_FAIL_COND_MSG(p_tag_name.is_empty(), "Tag name must not be empty.");

	flecs::entity entity = ecs_world.entity(static_cast<flecs::entity_t>(p_entity_id));
	ERR_FAIL_COND_MSG(!entity.is_alive(), "Entity ID is not alive.");

	const CharString tag_name_utf8 = p_tag_name.utf8();
	flecs::entity tag = ecs_world.lookup(tag_name_utf8.get_data());
	ERR_FAIL_COND_MSG(!tag.is_alive(), "Tag does not exist.");
	ecs_remove_id(ecs_world.c_ptr(), entity.id(), tag.id());
}

bool FlecsWorld::has_tag(int64_t p_entity_id, String p_tag_name) const {
	ERR_FAIL_COND_V_MSG(p_entity_id <= 0, false, "Entity ID must be a positive integer.");
	ERR_FAIL_COND_V_MSG(p_tag_name.is_empty(), false, "Tag name must not be empty.");

	flecs::entity entity = ecs_world.entity(static_cast<flecs::entity_t>(p_entity_id));
	ERR_FAIL_COND_V_MSG(!entity.is_alive(), false, "Entity ID is not alive.");

	const CharString tag_name_utf8 = p_tag_name.utf8();
	flecs::entity tag = ecs_world.lookup(tag_name_utf8.get_data());
	if (!tag.is_alive()) {
		return false;
	}
	return ecs_has_id(ecs_world.c_ptr(), entity.id(), tag.id());
}

PackedInt64Array FlecsWorld::get_entities_with_tag(String p_tag_name) const {
	ERR_FAIL_COND_V_MSG(p_tag_name.is_empty(), PackedInt64Array(), "Tag name must not be empty.");

	const CharString tag_name_utf8 = p_tag_name.utf8();
	flecs::entity tag = ecs_world.lookup(tag_name_utf8.get_data());
	if (!tag.is_alive()) {
		return PackedInt64Array();
	}

	PackedInt64Array entity_ids;
	ecs_world.each([&entity_ids, &tag, this](flecs::entity entity) {
		if (ecs_has_id(ecs_world.c_ptr(), entity.id(), tag.id())) {
			entity_ids.push_back(static_cast<int64_t>(entity.id()));
		}
	});
	return entity_ids;
}

void FlecsWorld::progress(double p_delta) {
	ecs_world.progress(static_cast<ecs_ftime_t>(p_delta));
}

int64_t FlecsWorld::get_entity_count() const {
	int64_t entity_count = 0;
	ecs_world.each([&entity_count](flecs::entity) {
		entity_count++;
	});
	return entity_count;
}
