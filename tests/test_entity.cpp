// Tests for src/entity.cpp: low/high entity slots, and try_move against
// walls and other entities. Built as part of tests/main.cpp; the includes are
// here so clangd can make sense of this file on its own.

#include "test.h"
#include "test_support.h"
#include "defer.h"
#include "entity.cpp"

using namespace hh;

// GameState is too big for the stack, so it lives on the heap. Zeroed, plus
// what game_render's init sets up: the world's scale, the reserved slot 0
// in both entity arrays, and an arena for the world's chunks and blocks.
static GameState* make_state() {
    GameState* state = static_cast<GameState*>(std::calloc(1, sizeof(GameState)));
    init_world(state->world, k_tile_side_in_meters, k_tile_side_in_pixels);
    state->low_entity_count = 1;
    state->high_entity_count = 1;
    state->world_arena = make_test_arena();
    return state;
}

// The point tile_rel into tile (x, y) on level 0. The tests lay rooms out in
// tiles, as generate_world does.
static WorldPosition at_tile(const World& world, i32 x, i32 y, Vec2 tile_rel) {
    return world_pos_from_tile(world, {.x = x, .y = y, .z = 0}, tile_rel);
}

// Where pos is from the bottom-left corner of tile (x, y) on its level: its
// tile_rel, if it's in that tile.
static Vec2 rel_to_tile(const World& world, const WorldPosition& pos, i32 x, i32 y) {
    return world_pos_diff(world, pos, world_pos_from_tile(world, {.x = x, .y = y, .z = pos.chunk.z}, {}));
}

// Which tile pos is in.
static Vec3i tile_of(const World& world, const WorldPosition& pos) {
    return tile_from_world_pos(world, pos);
}

// A high entity at pos with footprint dim. Tests skip set_camera, so it's
// made high whatever its level. The handle stays valid while more entities
// are added: promoting appends, and only demoting moves high slots.
static Entity add_test_entity(GameState& state, const WorldPosition& pos, Vec2 dim, bool collides = true) {
    const u32 low_index = add_entity(state, EntityType::None, pos);
    LowEntity& low = state.low_entities[low_index];
    low.collision_dim = dim;
    low.collides = collides;
    make_entity_high(state, low_index);
    return get_entity(state, low_index);
}

// Promoting and demoting keep low.high_index and high.low_index pointing at
// each other, including after a swap-remove moves the last high entity.
TEST(entity_high_low_links_survive_swap_remove) {
    GameState* state = make_state();
    defer(std::free(state));
    const u32 a = add_test_entity(*state, {}, {}).low_index;
    const u32 b = add_test_entity(*state, {}, {}).low_index;
    const u32 c = add_test_entity(*state, {}, {}).low_index;
    CHECK_EQ(state->high_entity_count, 4);

    // Demoting the first moves the last (c) into its slot.
    make_entity_low(*state, a);
    CHECK_EQ(state->high_entity_count, 3);
    CHECK(!get_entity(*state, a).high);
    for (u32 low_index : {b, c}) {
        const Entity e = get_entity(*state, low_index);
        CHECK(e.high != nullptr);
        CHECK_EQ(e.high->low_index, low_index);
    }

    // Demoting the last needs no move; promoting again appends.
    make_entity_low(*state, b);
    make_entity_high(*state, a);
    CHECK_EQ(state->high_entity_count, 3);
    for (u32 low_index : {a, c}) {
        const Entity e = get_entity(*state, low_index);
        CHECK(e.high != nullptr);
        CHECK_EQ(e.high->low_index, low_index);
    }
    CHECK(!get_entity(*state, b).high);

    // Out-of-range and reserved indices give an empty handle.
    CHECK(!get_entity(*state, 0).low);
    CHECK(!get_entity(*state, state->low_entity_count).low);
}

// A 3x3 floor at tiles (10..12, 10..12) on level 0, ringed by wall entities,
// made high since tests skip set_camera.
static void fill_walled_room(GameState& state) {
    for (i32 y = 9; y <= 13; y++) {
        for (i32 x = 9; x <= 13; x++) {
            if (x == 9 || x == 13 || y == 9 || y == 13) {
                add_wall(state, x, y, 0);
                make_entity_high(state, state.low_entity_count - 1);
            }
        }
    }
}

// Where tests park movers, which only try_move from elsewhere: far from the
// rooms they build, so they're never in the way.
static constexpr WorldPosition k_far_away = {.chunk = {-10, -10, 0}, .offset = {}};

// Zero size: the walls don't grow, so it collides exactly as a point.
static constexpr Vec2 k_point_dim = {};

TEST(try_move_stops_at_first_wall) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    // Open floor: not blocked, the whole move is taken.
    const WorldPosition center = at_tile(*world, 11, 11, Vec2::all(mid));
    MoveResult clear = try_move(*state, point, center, {0.3f, -0.2f});
    CHECK(!clear.blocked);
    CHECK_EQ(clear.t, 1.0f);
    CHECK_EQ(tile_of(*world, clear.new_pos).x, 11);
    CHECK_NEAR(rel_to_tile(*world, clear.new_pos, 11, 11), (Vec2{mid + 0.3f, mid - 0.2f}), 1e-5f);

    // Into the right wall, 0.05 away with a 0.1 move: stops halfway, just
    // short of the wall, with the normal pointing back out of it.
    const WorldPosition by_right = at_tile(*world, 12, 11, {side - 0.05f, mid});
    MoveResult right = try_move(*state, point, by_right, {0.1f, 0.0f});
    CHECK(right.blocked);
    CHECK_NEAR(right.t, 0.5f, 1e-3f);
    CHECK_EQ(tile_of(*world, right.new_pos).x, 12);
    const f32 right_x = rel_to_tile(*world, right.new_pos, 12, 11).x;
    CHECK(right_x < side);
    CHECK_NEAR(right_x, side, 1e-4f);
    CHECK_EQ(right.wall_normal, (Vec2{-1.0f, 0.0f}));

    // Into the left wall: normal points right.
    const WorldPosition by_left = at_tile(*world, 10, 11, {0.05f, mid});
    MoveResult left = try_move(*state, point, by_left, {-0.1f, 0.0f});
    CHECK(left.blocked);
    CHECK_EQ(tile_of(*world, left.new_pos).x, 10);
    CHECK_EQ(left.wall_normal, (Vec2{1.0f, 0.0f}));

    // Down into the bottom wall: normal points up (world y is up).
    const WorldPosition by_bottom = at_tile(*world, 11, 10, {mid, 0.05f});
    MoveResult bottom = try_move(*state, point, by_bottom, {0.0f, -0.1f});
    CHECK(bottom.blocked);
    CHECK_EQ(tile_of(*world, bottom.new_pos).y, 10);
    CHECK_EQ(bottom.wall_normal, (Vec2{0.0f, 1.0f}));

    // Diagonally toward the top-right corner, nearer the right wall than the
    // top one but moving so the top face is crossed first (t 0.4 vs 0.5).
    const WorldPosition by_corner = at_tile(*world, 12, 12, {side - 0.05f, side - 0.04f});
    MoveResult corner = try_move(*state, point, by_corner, {0.1f, 0.1f});
    CHECK(corner.blocked);
    CHECK_NEAR(corner.t, 0.4f, 2e-3f);  // less the skin, 1e-3 of this 0.1 move
    CHECK_EQ(corner.wall_normal, (Vec2{0.0f, -1.0f}));
}

TEST(try_move_does_not_tunnel_through_walls) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    // Nothing on the far side of the right wall, so only the path in
    // between is blocked.
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    const WorldPosition start = at_tile(*world, 12, 11, Vec2::all(mid));
    MoveResult move = try_move(*state, point, start, {2.0f * side, 0.0f});
    CHECK(move.blocked);
    CHECK_NEAR(move.t, 0.25f, 1e-3f);
    CHECK_EQ(tile_of(*world, move.new_pos).x, 12);
    CHECK_EQ(move.wall_normal, (Vec2{-1.0f, 0.0f}));
}

// Holding a direction into a wall: after the first stop, each frame's move
// is only the acceleration's 0.5 * a * dt^2, a couple of millimeters at
// 120 Hz. Backing off by a fraction of such a move was smaller than the
// rounding in the position, so a step could land just past the face and the
// next one walk through.
TEST(try_move_does_not_creep_through_walls) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    bool stayed = true;
    for (const Vec2 step : {Vec2{0.002f, 0.0f}, Vec2{-0.002f, 0.0f}, Vec2{0.0f, 0.002f}, Vec2{0.0f, -0.002f}}) {
        WorldPosition pos = at_tile(*world, 11, 11, Vec2::all(mid));
        for (u32 i = 0; i < 2000; i++) {
            // Varied sizes, so the stops land on many different roundings.
            const f32 scale = 0.25f + 0.05f * static_cast<f32>(i % 31);
            pos = try_move(*state, point, pos, scale * step).new_pos;
            const Vec3i tile = tile_of(*world, pos);
            stayed = stayed && tile.x >= 10 && tile.x <= 12 && tile.y >= 10 && tile.y <= 12;
        }
    }
    CHECK(stayed);

    // A start that rounding left a hair past the face still counts as
    // touching it, so moving further in is blocked.
    const WorldPosition hair_past = at_tile(*world, 13, 11, {0.00005f, mid});
    MoveResult into = try_move(*state, point, hair_past, {0.01f, 0.0f});
    CHECK(into.blocked);
    CHECK_EQ(into.t, 0.0f);
}

TEST(try_move_only_blocks_moving_into_a_face) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    // Resting exactly on the left wall's face: stepping away is free...
    const WorldPosition on_face = at_tile(*world, 10, 11, {0.0f, mid});
    MoveResult away = try_move(*state, point, on_face, {0.1f, 0.0f});
    CHECK(!away.blocked);
    CHECK_NEAR(rel_to_tile(*world, away.new_pos, 10, 11).x, 0.1f, 1e-5f);

    // ...and stepping into it goes nowhere.
    MoveResult into = try_move(*state, point, on_face, {-0.1f, 0.0f});
    CHECK(into.blocked);
    CHECK_EQ(into.t, 0.0f);
    CHECK_EQ(tile_of(*world, into.new_pos).x, 10);
    CHECK_EQ(into.new_pos.offset, on_face.offset);

    // Moving along a wall, parallel to its face, isn't blocked.
    const WorldPosition by_wall = at_tile(*world, 10, 11, {0.01f, mid});
    MoveResult along = try_move(*state, point, by_wall, {0.0f, side});
    CHECK(!along.blocked);
    CHECK_EQ(tile_of(*world, along.new_pos).y, 12);

    // Stuck inside a wall: the faces only block from outside, so it can
    // walk back out onto the floor.
    const WorldPosition in_wall = at_tile(*world, 13, 11, Vec2::all(mid));
    MoveResult out = try_move(*state, point, in_wall, {-side, 0.0f});
    CHECK(!out.blocked);
    CHECK_EQ(tile_of(*world, out.new_pos).x, 12);
}

TEST(try_move_keeps_entity_size_out_of_walls) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;
    const Entity mover = add_test_entity(*state, k_far_away, Vec2::all(0.5f));
    const f32 half = 0.25f;

    // From the room's center toward the right wall (the left face of tile
    // 13): the center stops half the width short of the face, not on it.
    // That's 2 * side - mid - half = 1.85 of the 2.0 move.
    const WorldPosition center = at_tile(*world, 11, 11, Vec2::all(mid));
    MoveResult right = try_move(*state, mover, center, {2.0f, 0.0f});
    CHECK(right.blocked);
    CHECK_NEAR(right.t, 0.925f, 1e-3f);
    CHECK_EQ(tile_of(*world, right.new_pos).x, 12);
    CHECK_NEAR(rel_to_tile(*world, right.new_pos, 12, 11).x, side - half, 1e-3f);
    CHECK_EQ(right.wall_normal, (Vec2{-1.0f, 0.0f}));

    // The center stays inside tile 12 the whole move, but the box's right
    // edge reaches into wall tile 13, so the search has to look past the
    // tiles the center passes through.
    const WorldPosition near_right = at_tile(*world, 12, 11, {side - 0.3f, mid});
    MoveResult edge = try_move(*state, mover, near_right, {0.1f, 0.0f});
    CHECK(edge.blocked);
    CHECK_NEAR(edge.t, 0.5f, 1e-3f);
    CHECK_NEAR(rel_to_tile(*world, edge.new_pos, 12, 11).x, side - half, 1e-3f);

    // Same for y: the box's bottom edge hits the wall row at y = 9.
    const WorldPosition near_bottom = at_tile(*world, 11, 10, {mid, 0.3f});
    MoveResult down = try_move(*state, mover, near_bottom, {0.0f, -0.1f});
    CHECK(down.blocked);
    CHECK_NEAR(rel_to_tile(*world, down.new_pos, 11, 10).y, half, 1e-3f);
    CHECK_EQ(down.wall_normal, (Vec2{0.0f, 1.0f}));
}

TEST(try_move_stops_at_entities) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    // A 0.5 m entity in the middle of the room, and movers one tile to its
    // left heading right, past it toward the wall. Absolute x: obstacle
    // 16.1, start 14.7. The movers themselves sit far away.
    const WorldPosition middle = at_tile(*world, 11, 11, Vec2::all(mid));
    const WorldPosition start = at_tile(*world, 10, 11, Vec2::all(mid));
    const Entity obstacle = add_test_entity(*state, middle, Vec2::all(0.5f));
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    const Entity mover = add_test_entity(*state, k_far_away, Vec2::all(0.5f));

    // A point stops half the obstacle's width short of its center: at
    // 15.85, 1.15 of the 2.0 move. It's hit before the wall behind it.
    MoveResult hit = try_move(*state, point, start, {2.0f, 0.0f});
    CHECK(hit.blocked);
    CHECK_NEAR(hit.t, 0.575f, 1e-3f);
    CHECK_EQ(tile_of(*world, hit.new_pos).x, 11);
    CHECK_NEAR(rel_to_tile(*world, hit.new_pos, 11, 11).x, 0.45f, 1e-3f);
    CHECK_EQ(hit.wall_normal, (Vec2{-1.0f, 0.0f}));

    // A mover with its own size stops half of both sizes short: at 15.6.
    MoveResult sized = try_move(*state, mover, start, {2.0f, 0.0f});
    CHECK(sized.blocked);
    CHECK_NEAR(sized.t, 0.45f, 1e-3f);
    CHECK_NEAR(rel_to_tile(*world, sized.new_pos, 11, 11).x, 0.2f, 1e-3f);

    // Passing 1 m above it: further than half of both sizes (0.5), so it's
    // missed.
    const WorldPosition above = at_tile(*world, 10, 12, {mid, 0.3f});
    CHECK(!try_move(*state, mover, above, {1.0f, 0.0f}).blocked);

    // Overlapping it, as two players spawned on the same spot are: only
    // moving into a face blocks, so they can walk apart either way.
    CHECK(!try_move(*state, mover, middle, {0.1f, 0.0f}).blocked);
    CHECK(!try_move(*state, mover, middle, {-0.1f, 0.0f}).blocked);

    // A mover doesn't block itself, even moving from where it stands.
    CHECK(!try_move(*state, obstacle, middle, {0.1f, 0.0f}).blocked);

    // Either side not colliding lets it through.
    obstacle.low->collides = false;
    CHECK(!try_move(*state, mover, start, {1.0f, 0.0f}).blocked);
    obstacle.low->collides = true;
    mover.low->collides = false;
    CHECK(!try_move(*state, mover, start, {1.0f, 0.0f}).blocked);
    mover.low->collides = true;

    // An entity on another level isn't in the way.
    obstacle.low->pos.chunk.z = 1;
    CHECK(!try_move(*state, mover, start, {1.0f, 0.0f}).blocked);
    obstacle.low->pos.chunk.z = 0;

    // Only high entities collide: once demoted, it's out of the way.
    make_entity_low(*state, obstacle.low_index);
    CHECK(!try_move(*state, mover, start, {1.0f, 0.0f}).blocked);
}

// A wall entity fills its tile exactly, so it blocks where a wall tile would:
// a point heading right stops at the tile's left edge.
TEST(add_wall_blocks_like_a_wall_tile) {
    GameState* state = make_state();
    defer(std::free(state));
    World* world = &state->world;
    fill_walled_room(*state);
    const f32 side = world->tile_side_in_meters;
    const f32 mid = 0.5f * side;

    add_wall(*state, 12, 11, 0);
    const Entity wall = get_entity(*state, state->low_entity_count - 1);
    CHECK(wall.low->type == EntityType::Wall);
    CHECK(wall.low->collides);
    CHECK_EQ(tile_of(*world, wall.low->pos).x, 12);
    CHECK_NEAR(rel_to_tile(*world, wall.low->pos, 12, 11), Vec2::all(mid), 1e-5f);
    CHECK_EQ(wall.low->collision_dim, Vec2::all(side));
    make_entity_high(*state, wall.low_index);

    // From the middle of tile 10 (x 14.7) toward the wall entity's left face
    // at 16.8, 2.1 of the 3.0 move, before the wall tiles at 18.2.
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    const WorldPosition start = at_tile(*world, 10, 11, Vec2::all(mid));
    MoveResult move = try_move(*state, point, start, {3.0f, 0.0f});
    CHECK(move.blocked);
    CHECK_NEAR(move.t, 0.7f, 1e-3f);
    CHECK_EQ(tile_of(*world, move.new_pos).x, 11);
    CHECK_NEAR(rel_to_tile(*world, move.new_pos, 11, 11).x, side, 1e-3f);
    CHECK_EQ(move.wall_normal, (Vec2{-1.0f, 0.0f}));
}

// Stairs fill their tile without colliding, and change levels only when a
// mover's center steps onto them, not while it's already on them.
TEST(stairs_trigger_on_stepping_onto_them) {
    GameState* state = make_state();
    defer(std::free(state));
    const f32 side = state->world.tile_side_in_meters;
    const f32 mid = 0.5f * side;

    add_stairs(*state, true, 11, 11, 0);
    const Entity up = get_entity(*state, state->low_entity_count - 1);
    make_entity_high(*state, up.low_index);
    add_stairs(*state, false, 13, 11, 0);
    make_entity_high(*state, state->low_entity_count - 1);
    CHECK(up.low->type == EntityType::StairsUp);
    CHECK(!up.low->collides);

    auto at = [&](i32 tile_x, f32 rel_x) {
        return at_tile(state->world, tile_x, 11, {rel_x, mid});
    };
    // Onto them from the left: up a level. Onto the down stairs: down.
    CHECK_EQ(stairs_level_change(*state, at(10, mid), at(11, 0.1f)), 1);
    CHECK_EQ(stairs_level_change(*state, at(12, mid), at(13, 0.1f)), -1);
    // Moving around on them, or off them: nothing.
    CHECK_EQ(stairs_level_change(*state, at(11, 0.1f), at(11, side - 0.1f)), 0);
    CHECK_EQ(stairs_level_change(*state, at(11, mid), at(12, mid)), 0);
    // Not reaching them: the tile's left edge is still outside.
    CHECK_EQ(stairs_level_change(*state, at(10, 0.1f), at(10, side - 0.01f)), 0);

    // Stairs on another level don't count, nor do ones that aren't high.
    WorldPosition upstairs_from = at(10, mid);
    WorldPosition upstairs_to = at(11, 0.1f);
    upstairs_from.chunk.z = 1;
    upstairs_to.chunk.z = 1;
    CHECK_EQ(stairs_level_change(*state, upstairs_from, upstairs_to), 0);
    make_entity_low(*state, up.low_index);
    CHECK_EQ(stairs_level_change(*state, at(10, mid), at(11, 0.1f)), 0);

    // They don't block movement.
    const Entity point = add_test_entity(*state, k_far_away, k_point_dim);
    make_entity_high(*state, up.low_index);
    CHECK(!try_move(*state, point, at(10, mid), {side, 0.0f}).blocked);
}

// The chunk lists in step with the entities: add_entity files an entity in
// its chunk, and set_entity_pos moves it across chunks and levels.
static u32 count_in_chunk(const World& world, i32 chunk_x, i32 chunk_y, i32 chunk_z, u32 low_index) {
    const WorldChunk* chunk = get_world_chunk(const_cast<World&>(world), {{chunk_x, chunk_y, chunk_z}});
    u32 count = 0;
    for (const WorldEntityBlock* block = chunk ? &chunk->first_block : nullptr; block; block = block->next) {
        for (u32 i = 0; i < block->entity_count; i++) {
            count += block->low_entity_index[i] == low_index ? 1u : 0u;
        }
    }
    return count;
}

TEST(entities_track_their_chunk) {
    GameState* state = make_state();
    defer(std::free(state));
    World& world = state->world;

    const WorldPosition start = world_pos_from_tile(world, {.x = 15, .y = 3, .z = 0});
    const u32 hero = add_entity(*state, EntityType::Hero, start);
    CHECK_EQ(count_in_chunk(world, 0, 0, 0, hero), 1);

    // Within the chunk: nothing moves.
    const WorldPosition same_chunk = world_pos_offset(world, start, {-1.0f, 0.0f});
    set_entity_pos(*state, hero, same_chunk);
    CHECK_EQ(count_in_chunk(world, 0, 0, 0, hero), 1);

    // Into the next chunk over.
    const WorldPosition next_chunk = world_pos_offset(world, start, {world.tile_side_in_meters, 0.0f});
    CHECK_EQ(tile_of(world, next_chunk).x, 16);
    set_entity_pos(*state, hero, next_chunk);
    CHECK_EQ(count_in_chunk(world, 0, 0, 0, hero), 0);
    CHECK_EQ(count_in_chunk(world, 1, 0, 0, hero), 1);
    CHECK_EQ(state->low_entities[hero].pos.chunk.x, 1);

    // Up a level, same x and y: a different chunk.
    WorldPosition upstairs = next_chunk;
    upstairs.chunk.z = 1;
    set_entity_pos(*state, hero, upstairs);
    CHECK_EQ(count_in_chunk(world, 1, 0, 0, hero), 0);
    CHECK_EQ(count_in_chunk(world, 1, 0, 1, hero), 1);
}

// More entities than a block holds, removed in an order that empties the
// first block while later ones are full, so blocks get freed and reused.
TEST(chunk_entity_blocks_grow_shrink_and_reuse) {
    GameState* state = make_state();
    defer(std::free(state));
    World& world = state->world;

    constexpr u32 count = 3 * k_entities_per_block + 5;
    const WorldPosition here = world_pos_from_tile(world, {.x = 2, .y = 2, .z = 0});
    const WorldPosition there = world_pos_from_tile(world, {.x = 40, .y = 2, .z = 0});  // chunk (2, 0)
    u32 indices[count];
    for (u32 i = 0; i < count; i++) {
        indices[i] = add_entity(*state, EntityType::Wall, here);
    }

    auto all_once = [&](i32 chunk_x, u32 first, u32 last) {
        bool ok = true;
        for (u32 i = first; i < last; i++) {
            ok = ok && count_in_chunk(world, chunk_x, 0, 0, indices[i]) == 1;
        }
        return ok;
    };
    auto total = [&](i32 chunk_x) {
        u32 n = 0;
        const WorldChunk* chunk = get_world_chunk(world, {{chunk_x, 0, 0}});
        for (const WorldEntityBlock* block = chunk ? &chunk->first_block : nullptr; block; block = block->next) {
            n += block->entity_count;
        }
        return n;
    };
    CHECK(all_once(0, 0, count));
    CHECK_EQ(total(0), count);
    const u64 used_after_fill = state->world_arena.used;

    // Move them away from the front, the oldest (deepest blocks) first.
    for (u32 i = 0; i < count; i++) {
        set_entity_pos(*state, indices[i], there);
    }
    CHECK_EQ(total(0), 0);
    CHECK(all_once(2, 0, count));
    CHECK_EQ(total(2), count);
    // The blocks chunk 0 gave up were reused for chunk 2: nothing new allocated.
    CHECK_EQ(state->world_arena.used, used_after_fill);

    // And back, newest first.
    for (u32 i = count; i-- > 0;) {
        set_entity_pos(*state, indices[i], here);
    }
    CHECK_EQ(total(2), 0);
    CHECK(all_once(0, 0, count));
    CHECK_EQ(state->world_arena.used, used_after_fill);
}
