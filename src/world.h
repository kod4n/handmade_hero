#pragma once
#include "types.h"
#include "vec.h"

namespace hh {

// How many tiles one screen shows.
inline constexpr u8 k_screen_tile_cols = 17;
inline constexpr u8 k_screen_tile_rows = 9;

inline constexpr f32 k_tile_side_in_meters = 1.4f;
inline constexpr f32 k_tile_side_in_pixels = 60.0f;

// Chunks are k_tiles_per_chunk x k_tiles_per_chunk tiles
// (World::chunk_side_in_meters on a side). Positions are kept per chunk (see WorldPosition); tiles exist only
// while generating the world, which places things through world_pos_from_tile.
inline constexpr i32 k_tiles_per_chunk = 16;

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

// A chunk coordinate, the key chunks are looked up by. z isn't chunked: every
// level has its own chunks, so chunk.z is the level.
struct ChunkPosition {
    Vec3i chunk;
    constexpr bool operator==(const ChunkPosition&) const = default;
};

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
    f32 chunk_side_in_meters;  // k_tiles_per_chunk tiles
    f32 tile_side_in_pixels;
    f32 meters_to_pixels;
    // The first chunk of each chain lives inline; the rest come from the arena.
    // Zeroed memory is an empty table.
    WorldChunk chunk_hash[k_chunk_hash_size];
    // Entity blocks emptied by change_entity_location, chained through next,
    // reused before allocating more.
    WorldEntityBlock* first_free;
};

// World y points up: +y is up, both in chunk coordinates and in offset.y.
// Only rendering flips it to match the top-down pixel buffer.
//
// A position in the world: the chunk it's in and the offset from that chunk's
// center in meters. Coordinates are signed with the origin in the middle, so
// the world extends in every direction from chunk (0, 0, 0). Offsets are kept
// in range (-half chunk <= offset < half chunk); move with world_pos_offset()
// so they stay that way. Measuring from the center rather than a corner keeps
// the offset small either way, so its floats keep the most precision.
struct WorldPosition {
    Vec3i chunk;  // z is the level; it changes only through stairs
    Vec2 offset;
};

inline constexpr ChunkPosition get_chunk_position(const WorldPosition& pos) {
    return {.chunk = pos.chunk};
}

}  // namespace hh
