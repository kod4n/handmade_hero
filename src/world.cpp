#pragma once
#include "arena.h"
#include "world.h"
#include "vec.h"
#include <cassert>
#include <cmath>

namespace hh {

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

// Carries an out-of-range offset within a tile into the absolute tile
// coordinate. Carrying into the next chunk falls out of the bit layout,
// including below tile 0 into negative chunks.
static void recanonicalize_coord(f32 tile_side, i32& tile, f32& tile_rel) {
    i32 carry = static_cast<i32>(floorf(tile_rel / tile_side));
    tile += carry;
    tile_rel -= static_cast<f32>(carry) * tile_side;
    // A tiny negative tile_rel can round up to exactly tile_side above.
    if (tile_rel >= tile_side) {
        tile++;
        tile_rel -= tile_side;
    }

    assert(tile_rel >= 0.0f && tile_rel < tile_side);
}

WorldPosition world_pos_offset(const World& world, WorldPosition pos, Vec2 delta) {
    pos.tile_rel += delta;
    recanonicalize_coord(world.tile_side_in_meters, pos.abs_tile.x, pos.tile_rel.x);
    recanonicalize_coord(world.tile_side_in_meters, pos.abs_tile.y, pos.tile_rel.y);
    return pos;
}

// a - b, in meters, within a level: z is ignored.
Vec2 world_pos_diff(const World& world, const WorldPosition& a, const WorldPosition& b) {
    const Vec2 d_tiles = {
        .x = static_cast<f32>(a.abs_tile.x - b.abs_tile.x),
        .y = static_cast<f32>(a.abs_tile.y - b.abs_tile.y),
    };
    return world.tile_side_in_meters * d_tiles + (a.tile_rel - b.tile_rel);
}

// The tile_rel of a tile's center. tile_rel is measured from the tile's
// bottom-left corner, so this is half a tile in from it on both axes.
Vec2 tile_center(const World& world) {
    return Vec2::all(0.5f * world.tile_side_in_meters);
}

}  // namespace hh
