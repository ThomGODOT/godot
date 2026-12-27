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
