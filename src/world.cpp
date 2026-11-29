#pragma once
#include "arena.h"
#include "intrinsics.h"
#include "world.h"
#include "vec.h"
#include <algorithm>
#include <cassert>
#include <cmath>

namespace hh {

// Sets the world's scale. Leaves the chunk table alone: zeroed, it's empty.
void init_world(World& world, f32 tile_side_in_meters, f32 tile_side_in_pixels) {
    world.tile_side_in_meters = tile_side_in_meters;
    world.chunk_side_in_meters = static_cast<f32>(k_tiles_per_chunk) * tile_side_in_meters;
    world.tile_side_in_pixels = tile_side_in_pixels;
    world.meters_to_pixels = tile_side_in_pixels / tile_side_in_meters;
}

// Finds the chunk at pos. If it doesn't exist yet, creates it, with an empty
// entity block, from `arena` when one is given, and returns null otherwise.
WorldChunk* get_world_chunk(World& world, ChunkPosition pos, Arena* arena = nullptr) {
    // Hashed as u32 so the multiplies wrap instead of overflowing.
    const Vec3i c = pos.chunk;
    u32 hash = static_cast<u32>(c.x) * 19 + static_cast<u32>(c.y) * 7 + static_cast<u32>(c.z) * 3;
    WorldChunk* chunk = &world.chunk_hash[hash & (k_chunk_hash_size - 1)];

    // Walk the chain. An unused head slot can be claimed directly; otherwise
    // a new chunk gets appended after the last one.
    while (chunk->in_use) {
        if (chunk->pos == pos) {
            return chunk;
        }
        if (!chunk->next_in_hash) {
            if (!arena) {
                return nullptr;
            }
            chunk->next_in_hash = arena->push<WorldChunk>();
            chunk = chunk->next_in_hash;
            break;
        }
        chunk = chunk->next_in_hash;
    }

    if (!arena) {
        return nullptr;
    }

    *chunk = {
        .in_use = true,
        .pos = pos,
        .first_block = {},
        .next_in_hash = nullptr,
    };
    return chunk;
}

// Whether a and b are in the same chunk, which includes being on the same level.
bool are_in_same_chunk(const WorldPosition& a, const WorldPosition& b) {
    return get_chunk_position(a) == get_chunk_position(b);
}

// Takes low entity `low_index` out of the list of the chunk holding pos.
// The hole is filled from the first block, so the list stays packed.
static void remove_entity_from_chunk(World& world, u32 low_index, const WorldPosition& pos) {
    WorldChunk* chunk = get_world_chunk(world, get_chunk_position(pos));
    assert(chunk);
    if (!chunk) {
        return;
    }
    WorldEntityBlock& first = chunk->first_block;
    for (WorldEntityBlock* block = &first; block; block = block->next) {
        for (u32 i = 0; i < block->entity_count; i++) {
            if (block->low_entity_index[i] != low_index) {
                continue;
            }
            // first is only empty when it's the only block, and this block
            // holds the entity, so first has at least one.
            assert(first.entity_count > 0);
            block->low_entity_index[i] = first.low_entity_index[--first.entity_count];
            if (first.entity_count == 0 && first.next) {
                // Refill first from the full block after it, and free that one.
                WorldEntityBlock* next = first.next;
                first = *next;
                next->next = world.first_free;
                world.first_free = next;
            }
            return;
        }
    }
    assert(false && "entity missing from its chunk");
}

// Adds low entity `low_index` to the list of the chunk holding pos, creating
// the chunk, and a block if the first one is full, from `arena`.
static void add_entity_to_chunk(Arena& arena, World& world, u32 low_index, const WorldPosition& pos) {
    WorldChunk* chunk = get_world_chunk(world, get_chunk_position(pos), &arena);
    WorldEntityBlock& first = chunk->first_block;
    if (first.entity_count == k_entities_per_block) {
        // Full: move its contents to a fresh block chained after it, and
        // start over in the (now empty) first block.
        WorldEntityBlock* spill = world.first_free;
        if (spill) {
            world.first_free = spill->next;
        } else {
            spill = arena.push<WorldEntityBlock>();
        }
        *spill = first;
        first.entity_count = 0;
        first.next = spill;
    }
    first.low_entity_index[first.entity_count++] = low_index;
}

// Keeps the chunk lists in step with low entity `low_index` moving from
// old_pos to new_pos. old_pos is null for an entity that isn't in any chunk
// yet (just added). Moving within a chunk changes nothing.
void change_entity_location(
    Arena& arena,
    World& world,
    u32 low_index,
    const WorldPosition* old_pos,
    const WorldPosition& new_pos
) {
    if (old_pos && are_in_same_chunk(*old_pos, new_pos)) {
        return;
    }
    if (old_pos) {
        remove_entity_from_chunk(world, low_index, *old_pos);
    }
    add_entity_to_chunk(arena, world, low_index, new_pos);
}

// Carries an offset that left its chunk into the chunk coordinate, so it
// ends up in -half <= offset < half. Half-open, so a point on the edge
// between two chunks is in exactly one: the one above.
static void recanonicalize_coord(f32 chunk_side, i32& chunk, f32& offset) {
    const f32 half = 0.5f * chunk_side;
    const i32 carry = static_cast<i32>(floorf((offset + half) / chunk_side));
    chunk += carry;
    offset -= static_cast<f32>(carry) * chunk_side;
    // Rounding in the divide or the subtract can leave it just past either end.
    if (offset >= half) {
        chunk++;
        offset -= chunk_side;
    } else if (offset < -half) {
        chunk--;
        offset += chunk_side;
    }

    assert(-half <= offset && offset < half);
}

WorldPosition world_pos_offset(const World& world, WorldPosition pos, Vec2 delta) {
    pos.offset += delta;
    recanonicalize_coord(world.chunk_side_in_meters, pos.chunk.x, pos.offset.x);
    recanonicalize_coord(world.chunk_side_in_meters, pos.chunk.y, pos.offset.y);
    return pos;
}

// a - b, in meters, within a level: z is ignored.
Vec2 world_pos_diff(const World& world, const WorldPosition& a, const WorldPosition& b) {
    const Vec2 d_chunks = vec_cast<f32>(vec_xy(a.chunk) - vec_xy(b.chunk));
    return world.chunk_side_in_meters * d_chunks + (a.offset - b.offset);
}

// The point tile_rel meters from the bottom-left corner of absolute tile
// abs_tile, z being the level. Only world generation thinks in tiles; this is
// where they turn into positions. Tiles line up with chunks: tile 0 of a chunk
// starts at its bottom-left corner, and floor_div puts tile -1 in chunk -1.
// The same tile always gives bit-identical results, so rendering can draw
// shared tile edges from it without seams.
WorldPosition world_pos_from_tile(const World& world, Vec3i abs_tile, Vec2 tile_rel) {
    const WorldPosition chunk_center = {
        .chunk =
            {
                .x = floor_div(abs_tile.x, k_tiles_per_chunk),
                .y = floor_div(abs_tile.y, k_tiles_per_chunk),
                .z = abs_tile.z,
            },
        .offset = {},
    };
    const Vec2 tile_in_chunk = vec_cast<f32>(vec_xy(abs_tile) - vec_xy(chunk_center.chunk) * k_tiles_per_chunk);
    const Vec2 from_chunk_corner = world.tile_side_in_meters * tile_in_chunk + tile_rel;
    return world_pos_offset(world, chunk_center, from_chunk_corner - Vec2::all(0.5f * world.chunk_side_in_meters));
}

// The center of absolute tile abs_tile: where tile entities and spawn points
// go. Pass a tile_rel of {} for the tile's bottom-left corner instead.
WorldPosition world_pos_from_tile(const World& world, Vec3i abs_tile) {
    return world_pos_from_tile(world, abs_tile, Vec2::all(0.5f * world.tile_side_in_meters));
}

// The absolute tile pos is in: the inverse of world_pos_from_tile. A point
// within float error of a tile edge may land in either tile, so use it for
// points well inside one, like a tile entity's center.
Vec3i tile_from_world_pos(const World& world, const WorldPosition& pos) {
    auto axis = [&](i32 chunk, f32 offset) {
        const f32 from_corner = offset + 0.5f * world.chunk_side_in_meters;
        const i32 tile = static_cast<i32>(floorf(from_corner / world.tile_side_in_meters));
        return chunk * k_tiles_per_chunk + std::clamp(tile, 0, k_tiles_per_chunk - 1);
    };
    return {.x = axis(pos.chunk.x, pos.offset.x), .y = axis(pos.chunk.y, pos.offset.y), .z = pos.chunk.z};
}

}  // namespace hh
