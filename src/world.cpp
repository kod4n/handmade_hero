#pragma once
#include "arena.h"
#include "world.h"
#include "vec.h"
#include <cassert>
#include <cmath>

namespace hh {

// Where an absolute tile coordinate lands: which chunk, and which tile in it.
// Negative coordinates floor into the chunk below: >> on a signed value is
// an arithmetic shift (defined since C++20), and masking the two's
// complement bits gives the tile counted up from that chunk's corner.
struct ChunkPosition {
    i32 chunk_x;
    i32 chunk_y;
    i32 chunk_z;
    u32 tile_x;
    u32 tile_y;
};

ChunkPosition get_chunk_position(i32 abs_tile_x, i32 abs_tile_y, i32 abs_tile_z) {
    ChunkPosition res = {
        .chunk_x = abs_tile_x >> k_chunk_shift,
        .chunk_y = abs_tile_y >> k_chunk_shift,
        .chunk_z = abs_tile_z,
        .tile_x = static_cast<u32>(abs_tile_x) & k_chunk_mask,
        .tile_y = static_cast<u32>(abs_tile_y) & k_chunk_mask,
    };
    return res;
}

// Finds the chunk at (chunk_x, chunk_y, chunk_z). If it doesn't exist yet,
// creates it, with an empty entity block, from `arena` when one is given, and
// returns null otherwise.
WorldChunk* get_world_chunk(World& world, i32 chunk_x, i32 chunk_y, i32 chunk_z, Arena* arena = nullptr) {
    // Hashed as u32 so the multiplies wrap instead of overflowing.
    u32 hash = static_cast<u32>(chunk_x) * 19 + static_cast<u32>(chunk_y) * 7 + static_cast<u32>(chunk_z) * 3;
    WorldChunk* chunk = &world.chunk_hash[hash & (k_chunk_hash_size - 1)];

    // Walk the chain. An unused head slot can be claimed directly; otherwise
    // a new chunk gets appended after the last one.
    while (chunk->in_use) {
        if (chunk->chunk_x == chunk_x && chunk->chunk_y == chunk_y && chunk->chunk_z == chunk_z) {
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
        .chunk_x = chunk_x,
        .chunk_y = chunk_y,
        .chunk_z = chunk_z,
        .first_block = {},
        .next_in_hash = nullptr,
    };
    return chunk;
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
