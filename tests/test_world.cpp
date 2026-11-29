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
    init_world(*world, k_tile_side_in_meters, k_tile_side_in_pixels);
    return world;
}

static bool is_canonical(const World& world, const WorldPosition& pos) {
    const f32 half = 0.5f * world.chunk_side_in_meters;
    return -half <= pos.offset.x && pos.offset.x < half && -half <= pos.offset.y && pos.offset.y < half;
}

TEST(world_pos_from_tile_floors_into_chunks) {
    World* world = make_world();
    defer(std::free(world));
    const f32 side = world->tile_side_in_meters;
    const f32 half_chunk = 0.5f * world->chunk_side_in_meters;

    // Tile 0 starts at the chunk's bottom-left corner; tile 15 is its last.
    const WorldPosition first = world_pos_from_tile(*world, {0, 0, 3}, {});
    CHECK((first.chunk == Vec3i{0, 0, 3}));  // z isn't chunked
    CHECK_EQ(first.offset, Vec2::all(-half_chunk));
    const WorldPosition last = world_pos_from_tile(*world, {15, 15, 0});
    CHECK((last.chunk == Vec3i{0, 0, 0}));
    CHECK_NEAR(last.offset, Vec2::all(half_chunk - 0.5f * side), 1e-5f);

    const WorldPosition next = world_pos_from_tile(*world, {16, 33, 0}, {});
    CHECK((next.chunk == Vec3i{1, 2, 0}));
    CHECK_NEAR(next.offset, (Vec2{-half_chunk, -half_chunk + side}), 1e-5f);

    // Negative tiles floor into the chunks below 0.
    CHECK((world_pos_from_tile(*world, {-1, -16, -2}).chunk == Vec3i{-1, -1, -2}));
    CHECK((world_pos_from_tile(*world, {-17, 0, 0}).chunk == Vec3i{-2, 0, 0}));

    // A tile_rel past the tile carries on into the next ones.
    const WorldPosition carried = world_pos_from_tile(*world, {15, 0, 0}, {side, 0.0f});
    CHECK_EQ(carried.chunk.x, 1);
    CHECK(is_canonical(*world, carried));
}

// Every tile's center maps back to that tile, across chunk edges and the origin.
TEST(tile_from_world_pos_inverts_world_pos_from_tile) {
    World* world = make_world();
    defer(std::free(world));
    bool ok = true;
    for (i32 y = -40; y <= 40; y++) {
        for (i32 x = -40; x <= 40; x++) {
            const Vec3i tile = {x, y, 1};
            ok = ok && tile_from_world_pos(*world, world_pos_from_tile(*world, tile)) == tile;
        }
    }
    CHECK(ok);
}

// Tile edges are where they'd be laid end to end, including across chunks.
TEST(world_pos_from_tile_spaces_tiles_evenly) {
    World* world = make_world();
    defer(std::free(world));
    const f32 side = world->tile_side_in_meters;
    const WorldPosition origin = world_pos_from_tile(*world, {});
    for (i32 x : {-33, -17, -16, -1, 1, 15, 16, 17, 40}) {
        const Vec2 d = world_pos_diff(*world, world_pos_from_tile(*world, {x, -x, 0}), origin);
        CHECK_NEAR(d, (Vec2{static_cast<f32>(x) * side, static_cast<f32>(-x) * side}), 1e-4f);
    }
}

TEST(world_pos_offset_carries_into_neighbor_chunks) {
    World* world = make_world();
    defer(std::free(world));
    const f32 chunk = world->chunk_side_in_meters;
    const f32 half = 0.5f * chunk;
    const WorldPosition start = {.chunk = {5, 5, 0}, .offset = {half - 0.3f, 0.7f}};

    WorldPosition right = world_pos_offset(*world, start, {1.0f, 0.0f});
    CHECK_EQ(right.chunk.x, 6);
    CHECK_NEAR(right.offset.x, -half + 0.7f, 1e-5f);
    CHECK_EQ(right.chunk.y, 5);  // the other axis is untouched
    CHECK_EQ(right.offset.y, start.offset.y);

    WorldPosition within = world_pos_offset(*world, start, {-1.0f, 0.0f});
    CHECK_EQ(within.chunk.x, 5);
    CHECK_NEAR(within.offset.x, half - 1.3f, 1e-5f);

    WorldPosition far_up = world_pos_offset(*world, start, {0.0f, 5.0f * chunk + 0.2f});
    CHECK_EQ(far_up.chunk.y, 10);
    CHECK_NEAR(far_up.offset.y, 0.9f, 1e-4f);

    WorldPosition far_down = world_pos_offset(*world, start, {0.0f, -3.0f * chunk});
    CHECK_EQ(far_down.chunk.y, 2);
    CHECK_NEAR(far_down.offset.y, 0.7f, 1e-4f);

    // Landing exactly on the edge belongs to the chunk above it.
    WorldPosition on_edge = world_pos_offset(*world, {.chunk = {5, 0, 0}}, {half, 0.0f});
    CHECK_EQ(on_edge.chunk.x, 6);
    CHECK_EQ(on_edge.offset.x, -half);
}

TEST(world_pos_offset_tiny_negative_stays_canonical) {
    World* world = make_world();
    defer(std::free(world));
    const f32 half = 0.5f * world->chunk_side_in_meters;
    const WorldPosition bottom_edge = {.chunk = {5, 0, 0}, .offset = {-half, 0.0f}};

    // Just below the chunk's bottom edge: carried into the chunk below, at
    // its top.
    WorldPosition pos = world_pos_offset(*world, bottom_edge, {-1e-6f, 0.0f});
    CHECK(is_canonical(*world, pos));
    CHECK_EQ(pos.chunk.x, 4);

    // Too small to change -half at all: it stays put.
    pos = world_pos_offset(*world, bottom_edge, {-1e-8f, 0.0f});
    CHECK(is_canonical(*world, pos));
    CHECK_EQ(pos.chunk.x, 5);
    CHECK_EQ(pos.offset.x, -half);
}

TEST(world_pos_offset_left_of_zero_goes_negative) {
    World* world = make_world();
    defer(std::free(world));
    const f32 half = 0.5f * world->chunk_side_in_meters;

    WorldPosition pos = world_pos_offset(*world, {.offset = {-half + 0.5f, 0.0f}}, {-1.0f, 0.0f});
    CHECK_EQ(pos.chunk.x, -1);
    CHECK_NEAR(pos.offset.x, half - 0.5f, 1e-5f);
    CHECK(is_canonical(*world, pos));
}

TEST(negative_tiles_get_their_own_chunks) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // Tile (-1, -1) and tile (15, 15) are in different chunks.
    const ChunkPosition neg = get_chunk_position(world_pos_from_tile(*world, {-1, -1, 0}));
    const ChunkPosition pos = get_chunk_position(world_pos_from_tile(*world, {15, 15, 0}));
    WorldChunk* neg_chunk = get_world_chunk(*world, neg, &arena);
    WorldChunk* pos_chunk = get_world_chunk(*world, pos, &arena);
    CHECK(neg_chunk != nullptr && pos_chunk != nullptr && neg_chunk != pos_chunk);
    CHECK_EQ(neg_chunk->pos.chunk.x, -1);
    CHECK_EQ(neg_chunk->pos.chunk.y, -1);
    CHECK(get_world_chunk(*world, {{-1, -1, 0}}) == neg_chunk);
}

TEST(random_walk_stays_canonical_and_tracks_distance) {
    World* world = make_world();
    defer(std::free(world));

    // Starts in chunk 0, so the walk crosses into negative chunks and back.
    const WorldPosition start = {.offset = {0.1f, 1.3f}};
    WorldPosition pos = start;
    double total_dx = 0.0;
    double total_dy = 0.0;
    bool canonical = true;
    RandomSeries series = {.index = 3};
    for (int i = 0; i < 10000; i++) {
        // Steps up to 10 m either way, so some cross a chunk edge.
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
    const f32 chunk = world->chunk_side_in_meters;

    const WorldPosition a = {.chunk = {7, 3, 0}, .offset = {0.2f, 0.5f}};
    const WorldPosition b = {.chunk = {5, 4, 0}, .offset = {1.0f, 0.5f}};

    Vec2 ab = world_pos_diff(*world, a, b);
    CHECK_NEAR(ab.x, 2.0f * chunk - 0.8f, 1e-5f);
    CHECK_NEAR(ab.y, -chunk, 1e-5f);

    Vec2 ba = world_pos_diff(*world, b, a);
    CHECK_NEAR(ba.x, -ab.x, 1e-5f);
    CHECK_NEAR(ba.y, -ab.y, 1e-5f);

    // Across the origin: chunk -1 is one chunk left of chunk 0.
    const WorldPosition minus_one = {.chunk = {-1, 0, 0}, .offset = {0.5f, 0.0f}};
    const WorldPosition one = {.chunk = {1, 0, 0}, .offset = {0.5f, 0.0f}};
    CHECK_NEAR(world_pos_diff(*world, minus_one, one).x, -2.0f * chunk, 1e-5f);
    CHECK_NEAR(world_pos_diff(*world, one, minus_one).x, 2.0f * chunk, 1e-5f);

    // z is ignored.
    WorldPosition other_level = a;
    other_level.chunk.z = 9;
    CHECK_NEAR(world_pos_diff(*world, other_level, a).x, 0.0f, 0.0f);
}

TEST(world_chunk_lookup_does_not_allocate) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    CHECK(get_world_chunk(*world, {{1, 2, 3}}) == nullptr);
    CHECK_EQ(arena.used, 0);

    // A head slot is claimed in place, so creating it allocates nothing.
    WorldChunk* created = get_world_chunk(*world, {{1, 2, 3}}, &arena);
    CHECK(created != nullptr);
    CHECK_EQ(arena.used, 0);
    CHECK(created->in_use);
    CHECK_EQ(created->pos.chunk.x, 1);
    CHECK_EQ(created->pos.chunk.y, 2);
    CHECK_EQ(created->pos.chunk.z, 3);
    // It starts with an empty entity block.
    CHECK_EQ(created->first_block.entity_count, 0);
    CHECK(created->first_block.next == nullptr);

    // Found again with or without an arena.
    CHECK(get_world_chunk(*world, {{1, 2, 3}}) == created);
    CHECK(get_world_chunk(*world, {{1, 2, 3}}, &arena) == created);
    CHECK_EQ(arena.used, 0);
}

TEST(world_chunk_at_origin_is_found) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // A zeroed slot already has coordinate (0, 0, 0); in_use is what tells
    // an unused slot from the origin chunk.
    CHECK(get_world_chunk(*world, {{0, 0, 0}}) == nullptr);
    WorldChunk* origin = get_world_chunk(*world, {{0, 0, 0}}, &arena);
    CHECK(origin == &world->chunk_hash[0]);
    CHECK(get_world_chunk(*world, {{0, 0, 0}}) == origin);
}

TEST(world_chunk_hash_collisions_chain) {
    World* world = make_world();
    defer(std::free(world));
    Arena arena = make_test_arena();

    // hash = x * 19 + y * 7 + z * 3: all three of these hash to 133.
    WorldChunk* a = get_world_chunk(*world, {{7, 0, 0}}, &arena);
    WorldChunk* b = get_world_chunk(*world, {{0, 19, 0}}, &arena);
    CHECK(a != nullptr && b != nullptr && a != b);
    CHECK(&world->chunk_hash[133] == a);
    CHECK(world->chunk_hash[133].next_in_hash == b);

    CHECK(get_world_chunk(*world, {{7, 0, 0}}) == a);
    CHECK(get_world_chunk(*world, {{0, 19, 0}}) == b);

    // Same slot, not in the chain.
    const u64 used = arena.used;
    CHECK(get_world_chunk(*world, {{0, 1, 42}}) == nullptr);
    CHECK_EQ(arena.used, used);

    // Collide only after masking, and differ in just one coordinate, so
    // matching has to compare each of x, y and z.
    WorldChunk* origin = get_world_chunk(*world, {{0, 0, 0}}, &arena);
    WorldChunk* far_x = get_world_chunk(*world, {{4096, 0, 0}}, &arena);
    WorldChunk* far_y = get_world_chunk(*world, {{0, 4096, 0}}, &arena);
    WorldChunk* far_z = get_world_chunk(*world, {{0, 0, 4096}}, &arena);
    CHECK(origin != far_x && origin != far_y && origin != far_z);
    CHECK(far_x != far_y && far_y != far_z && far_x != far_z);
    CHECK(get_world_chunk(*world, {{0, 0, 0}}) == origin);
    CHECK(get_world_chunk(*world, {{4096, 0, 0}}) == far_x);
    CHECK(get_world_chunk(*world, {{0, 4096, 0}}) == far_y);
    CHECK(get_world_chunk(*world, {{0, 0, 4096}}) == far_z);
}
