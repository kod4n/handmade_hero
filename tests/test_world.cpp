// Tests for src/world.cpp. Built as part of tests/main.cpp; the includes are here
// so clangd can make sense of this file on its own.

#include "test.h"
#include "test_support.h"
#include "defer.h"
#include "random.h"
#include "world.cpp"

using namespace hh;

// World is too big for the stack, so it lives on the heap. Zeroed is empty.
static World* make_world() {
    World* world = static_cast<World*>(std::calloc(1, sizeof(World)));
    world->tile_side_in_meters = k_tile_side_in_meters;
    world->tile_side_in_pixels = k_tile_side_in_pixels;
    world->meters_to_pixels = k_tile_side_in_pixels / k_tile_side_in_meters;
    return world;
}

static bool is_canonical(const World& world, const WorldPosition& pos) {
    const f32 side = world.tile_side_in_meters;
    return pos.tile_rel.x >= 0.0f && pos.tile_rel.x < side && pos.tile_rel.y >= 0.0f && pos.tile_rel.y < side;
}

TEST(chunk_position_splits_bits) {
    ChunkPosition last_in_chunk = get_chunk_position(15, 15, 3);
    CHECK_EQ(last_in_chunk.chunk_x, 0);
    CHECK_EQ(last_in_chunk.tile_x, 15);
    CHECK_EQ(last_in_chunk.chunk_y, 0);
    CHECK_EQ(last_in_chunk.tile_y, 15);
    CHECK_EQ(last_in_chunk.chunk_z, 3);  // z isn't chunked

    ChunkPosition first_in_next = get_chunk_position(16, 33, 0);
    CHECK_EQ(first_in_next.chunk_x, 1);
    CHECK_EQ(first_in_next.tile_x, 0);
    CHECK_EQ(first_in_next.chunk_y, 2);
    CHECK_EQ(first_in_next.tile_y, 1);

    // Negative tiles floor into the chunk below 0.
    ChunkPosition minus_one = get_chunk_position(-1, -16, -2);
    CHECK_EQ(minus_one.chunk_x, -1);
    CHECK_EQ(minus_one.tile_x, 15);
    CHECK_EQ(minus_one.chunk_y, -1);
    CHECK_EQ(minus_one.tile_y, 0);
    CHECK_EQ(minus_one.chunk_z, -2);

    ChunkPosition minus_seventeen = get_chunk_position(-17, 0, 0);
    CHECK_EQ(minus_seventeen.chunk_x, -2);
    CHECK_EQ(minus_seventeen.tile_x, 15);
}

TEST(world_pos_offset_carries_into_neighbor_tiles) {
    World* world = make_world();
    defer(std::free(world));
    const f32 side = world->tile_side_in_meters;
    const WorldPosition start = {.abs_tile = {.x = 5, .y = 5, .z = 0}, .tile_rel = {0.7f, 0.7f}};

    WorldPosition right = world_pos_offset(*world, start, {1.0f, 0.0f});
    CHECK_EQ(right.abs_tile.x, 6);
    CHECK_NEAR(right.tile_rel.x, 0.3f, 1e-5f);
    CHECK_EQ(right.abs_tile.y, 5);  // the other axis is untouched
    CHECK_EQ(right.tile_rel.y, start.tile_rel.y);

    WorldPosition left = world_pos_offset(*world, start, {-1.0f, 0.0f});
    CHECK_EQ(left.abs_tile.x, 4);
    CHECK_NEAR(left.tile_rel.x, 1.1f, 1e-5f);

    WorldPosition far_up = world_pos_offset(*world, start, {0.0f, 5.0f * side + 0.2f});
    CHECK_EQ(far_up.abs_tile.y, 10);
    CHECK_NEAR(far_up.tile_rel.y, 0.9f, 1e-5f);

    WorldPosition far_down = world_pos_offset(*world, start, {0.0f, -3.0f * side});
    CHECK_EQ(far_down.abs_tile.y, 2);
    CHECK_NEAR(far_down.tile_rel.y, 0.7f, 1e-5f);

    // Landing exactly on the boundary belongs to the next tile.
    WorldPosition on_edge = world_pos_offset(*world, {.abs_tile = {.x = 5}}, {side, 0.0f});
    CHECK_EQ(on_edge.abs_tile.x, 6);
    CHECK_EQ(on_edge.tile_rel.x, 0.0f);
}

TEST(world_pos_offset_tiny_negative_stays_canonical) {
    World* world = make_world();
    defer(std::free(world));

    // -1e-8 + 1.4 rounds to exactly 1.4f: the case recanonicalize_coord
    // corrects after the floor.
    WorldPosition pos = world_pos_offset(*world, {.abs_tile = {.x = 5}}, {-1e-8f, 0.0f});
    CHECK(is_canonical(*world, pos));
    CHECK_EQ(pos.abs_tile.x, 5);
    CHECK_EQ(pos.tile_rel.x, 0.0f);
}

TEST(world_pos_offset_left_of_zero_goes_negative) {
    World* world = make_world();
    defer(std::free(world));

    WorldPosition pos = world_pos_offset(*world, {.tile_rel = {0.5f, 0.5f}}, {-1.0f, 0.0f});
    CHECK_EQ(pos.abs_tile.x, -1);
    CHECK_NEAR(pos.tile_rel.x, 0.9f, 1e-5f);
    CHECK(is_canonical(*world, pos));
}

TEST(negative_tiles_get_their_own_chunks) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // Tile (-1, -1) and tile (15, 15) share their low bits but not a chunk.
    const ChunkPosition neg = get_chunk_position(-1, -1, 0);
    const ChunkPosition pos = get_chunk_position(15, 15, 0);
    WorldChunk* neg_chunk = get_world_chunk(*world, neg.chunk_x, neg.chunk_y, neg.chunk_z, &arena);
    WorldChunk* pos_chunk = get_world_chunk(*world, pos.chunk_x, pos.chunk_y, pos.chunk_z, &arena);
    CHECK(neg_chunk != nullptr && pos_chunk != nullptr && neg_chunk != pos_chunk);
    CHECK_EQ(neg_chunk->chunk_x, -1);
    CHECK_EQ(neg_chunk->chunk_y, -1);
    CHECK(get_world_chunk(*world, -1, -1, 0) == neg_chunk);
}

TEST(random_walk_stays_canonical_and_tracks_distance) {
    World* world = make_world();
    defer(std::free(world));

    // Starts at tile 0, so the walk crosses into negative tiles and back.
    const WorldPosition start = {.tile_rel = {0.1f, 1.3f}};
    WorldPosition pos = start;
    double total_dx = 0.0;
    double total_dy = 0.0;
    bool canonical = true;
    RandomSeries series = {.index = 3};
    for (int i = 0; i < 10000; i++) {
        // Steps up to 10 m either way, several tiles at once.
        const f32 dx = static_cast<f32>(static_cast<i32>(random_choice(series, 2001)) - 1000) / 100.0f;
        const f32 dy = static_cast<f32>(static_cast<i32>(random_choice(series, 2001)) - 1000) / 100.0f;
        pos = world_pos_offset(*world, pos, {dx, dy});
        total_dx += static_cast<double>(dx);
        total_dy += static_cast<double>(dy);
        canonical = canonical && is_canonical(*world, pos);
    }
    CHECK(canonical);

    Vec2 diff = world_pos_diff(*world, pos, start);
    CHECK_NEAR(diff.x, total_dx, 0.01);
    CHECK_NEAR(diff.y, total_dy, 0.01);
}

TEST(world_pos_diff_is_signed) {
    World* world = make_world();
    defer(std::free(world));
    const f32 side = world->tile_side_in_meters;

    const WorldPosition a = {.abs_tile = {.x = 7, .y = 3}, .tile_rel = {0.2f, 0.5f}};
    const WorldPosition b = {.abs_tile = {.x = 5, .y = 4}, .tile_rel = {1.0f, 0.5f}};

    Vec2 ab = world_pos_diff(*world, a, b);
    CHECK_NEAR(ab.x, 2.0f * side - 0.8f, 1e-5f);
    CHECK_NEAR(ab.y, -side, 1e-5f);

    Vec2 ba = world_pos_diff(*world, b, a);
    CHECK_NEAR(ba.x, -ab.x, 1e-5f);
    CHECK_NEAR(ba.y, -ab.y, 1e-5f);

    // Across the origin: tile -1 is one tile left of tile 0.
    const WorldPosition minus_one = {.abs_tile = {.x = -1}, .tile_rel = {0.5f, 0.0f}};
    const WorldPosition one = {.abs_tile = {.x = 1}, .tile_rel = {0.5f, 0.0f}};
    CHECK_NEAR(world_pos_diff(*world, minus_one, one).x, -2.0f * side, 1e-5f);
    CHECK_NEAR(world_pos_diff(*world, one, minus_one).x, 2.0f * side, 1e-5f);

    // z is ignored.
    WorldPosition other_level = a;
    other_level.abs_tile.z = 9;
    CHECK_NEAR(world_pos_diff(*world, other_level, a).x, 0.0f, 0.0f);
}

TEST(world_chunk_lookup_does_not_allocate) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    CHECK(get_world_chunk(*world, 1, 2, 3) == nullptr);
    CHECK_EQ(arena.used, 0);

    // A head slot is claimed in place, so creating it allocates nothing.
    WorldChunk* created = get_world_chunk(*world, 1, 2, 3, &arena);
    CHECK(created != nullptr);
    CHECK_EQ(arena.used, 0);
    CHECK(created->in_use);
    CHECK_EQ(created->chunk_x, 1);
    CHECK_EQ(created->chunk_y, 2);
    CHECK_EQ(created->chunk_z, 3);
    // It starts with an empty entity block.
    CHECK_EQ(created->first_block.entity_count, 0);
    CHECK(created->first_block.next == nullptr);

    // Found again with or without an arena.
    CHECK(get_world_chunk(*world, 1, 2, 3) == created);
    CHECK(get_world_chunk(*world, 1, 2, 3, &arena) == created);
    CHECK_EQ(arena.used, 0);
}

TEST(world_chunk_at_origin_is_found) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // A zeroed slot already has coordinate (0, 0, 0); in_use is what tells
    // an unused slot from the origin chunk.
    CHECK(get_world_chunk(*world, 0, 0, 0) == nullptr);
    WorldChunk* origin = get_world_chunk(*world, 0, 0, 0, &arena);
    CHECK(origin == &world->chunk_hash[0]);
    CHECK(get_world_chunk(*world, 0, 0, 0) == origin);
}

TEST(world_chunk_hash_collisions_chain) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // hash = x * 19 + y * 7 + z * 3: all three of these hash to 133.
    WorldChunk* a = get_world_chunk(*world, 7, 0, 0, &arena);
    WorldChunk* b = get_world_chunk(*world, 0, 19, 0, &arena);
    CHECK(a != nullptr && b != nullptr && a != b);
    CHECK(&world->chunk_hash[133] == a);
    CHECK(world->chunk_hash[133].next_in_hash == b);

    CHECK(get_world_chunk(*world, 7, 0, 0) == a);
    CHECK(get_world_chunk(*world, 0, 19, 0) == b);

    // Same slot, not in the chain.
    const u64 used = arena.used;
    CHECK(get_world_chunk(*world, 0, 1, 42) == nullptr);
    CHECK_EQ(arena.used, used);

    // Collide only after masking, and differ in just one coordinate, so
    // matching has to compare each of x, y and z.
    WorldChunk* origin = get_world_chunk(*world, 0, 0, 0, &arena);
    WorldChunk* far_x = get_world_chunk(*world, 4096, 0, 0, &arena);
    WorldChunk* far_y = get_world_chunk(*world, 0, 4096, 0, &arena);
    WorldChunk* far_z = get_world_chunk(*world, 0, 0, 4096, &arena);
    CHECK(origin != far_x && origin != far_y && origin != far_z);
    CHECK(far_x != far_y && far_y != far_z && far_x != far_z);
    CHECK(get_world_chunk(*world, 0, 0, 0) == origin);
    CHECK(get_world_chunk(*world, 4096, 0, 0) == far_x);
    CHECK(get_world_chunk(*world, 0, 4096, 0) == far_y);
    CHECK(get_world_chunk(*world, 0, 0, 4096) == far_z);
}
