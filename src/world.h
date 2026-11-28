#pragma once
#include "types.h"
#include "vec.h"

namespace hh {

// How many tiles one screen shows.
inline constexpr u8 k_screen_tile_cols = 17;
inline constexpr u8 k_screen_tile_rows = 9;

inline constexpr f32 k_tile_side_in_meters = 1.4f;
inline constexpr f32 k_tile_side_in_pixels = 60.0f;

// Chunks are k_chunk_dim x k_chunk_dim tiles. An absolute tile coordinate
// keeps the chunk index in its high bits and the tile within the chunk in
// its low k_chunk_shift bits. Coordinates are signed, so the arithmetic shift
// floors: tile -1 is tile 15 of chunk -1.
inline constexpr u32 k_chunk_shift = 4;
inline constexpr u32 k_chunk_dim = 1u << k_chunk_shift;

// Chunks live in a hash table keyed on their chunk coordinate and are only
// allocated once something is put in them, so storage scales with the parts
// of the world actually in use rather than with its extent.
inline constexpr u32 k_chunk_hash_size = 4096;  // must be a power of two
static_assert((k_chunk_hash_size & (k_chunk_hash_size - 1)) == 0);

// The world stores entities, not tiles: each chunk lists the low entities
// whose position is in it, k_entities_per_block at a time in a chain of
// blocks, so finding what's near a point only looks at nearby chunks. The
// entities themselves live in GameState::low_entities; change_entity_location
// keeps the lists in step with their positions.
inline constexpr u32 k_entities_per_block = 16;

// Only the chunk's first block (inline in WorldChunk) is ever partly full:
// entities are added to it, and a removal refills the hole from it. When it
// fills, its contents move to a new block chained after it; when it empties,
// the next block's contents move back into it.
struct WorldEntityBlock {
    u32 entity_count;
    u32 low_entity_index[k_entities_per_block];
    WorldEntityBlock* next;
};

// Which chunk an absolute tile coordinate is in. Both are Vec3i, so chunk
// coordinates get their own type: passing a tile coordinate where a chunk is
// expected is then a compile error, not a lookup of the wrong chunk.
// z isn't chunked: every level has its own chunks, so chunk.z is the absolute
// tile z.
struct ChunkPosition {
    Vec3i chunk;
    constexpr bool operator==(const ChunkPosition&) const = default;
};

// Negative coordinates floor into the chunk below: >> on a signed value is
// an arithmetic shift (defined since C++20), so tile -1 is in chunk -1.
inline constexpr ChunkPosition get_chunk_position(Vec3i abs_tile) {
    return {
        .chunk = {
            .x = abs_tile.x >> k_chunk_shift,
            .y = abs_tile.y >> k_chunk_shift,
            .z = abs_tile.z,
        }
    };
}

struct WorldChunk {
    bool in_use;  // false marks an unused hash slot; every coordinate, (0, 0, 0) included, is valid
    ChunkPosition pos;
    WorldEntityBlock first_block;  // inline, so a chunk with few entities needs no more allocation
    WorldChunk* next_in_hash;      // next chunk whose coordinate hashes to the same slot
};

// Tiles are square. Game logic works in meters; only rendering converts to
// pixels, via meters_to_pixels.
struct World {
    f32 tile_side_in_meters;
    f32 tile_side_in_pixels;
    f32 meters_to_pixels;
    // The first chunk of each chain lives inline; the rest come from the arena.
    // Zeroed memory is an empty table.
    WorldChunk chunk_hash[k_chunk_hash_size];
    // Entity blocks emptied by change_entity_location, chained through next,
    // reused before allocating more.
    WorldEntityBlock* first_free;
};

// World y points up: +y is up, both in tile coordinates and in tile_rel.y.
// Only rendering flips it to match the top-down pixel buffer.
//
// A position in the world: an absolute tile coordinate (chunk in the high
// bits, tile within the chunk in the low bits) and the offset within that
// tile in meters. Coordinates are signed with the origin in the middle, so
// the world extends in every direction from (0, 0, 0). tile_rel is always in
// range (0 <= tile_rel < tile side); move with world_pos_offset() so it stays that way.
struct WorldPosition {
    Vec3i abs_tile;  // z is the level; it changes only through stairs
    Vec2 tile_rel;
};

inline constexpr ChunkPosition get_chunk_position(const WorldPosition& pos) {
    return get_chunk_position(pos.abs_tile);
}

}  // namespace hh
