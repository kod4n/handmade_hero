#pragma once

#include "platform.h"  // IWYU pragma: export
#include "types.h"
#include "arena.h"
#include "world.h"
#include "render.h"
#include <numbers>

namespace hh {

inline constexpr f32 k_pi = std::numbers::pi_v<f32>;

// Which way the hero sprite faces; indexes GameState::hero.
enum class Facing : u32 {
    Front,  // toward the camera, moving down
    Back,   // away from the camera, moving up
    Left,
    Right,
    Count,
};

enum class CameraMode : u32 {
    Room,    // centered on the room (screen) the player is in
    Follow,  // centered on the player
};

enum class EntityType : u32 {
    None,
    Hero,
    Wall,
    StairsUp,    // stepping onto it moves a hero up a level; doesn't collide
    StairsDown,  // same, down a level
};

struct LowEntity {
    EntityType type;     // type of entity
    WorldPosition pos;   // center of the ground footprint: a hero's feet, a wall's middle
    f32 width;           // meters, of the drawn body
    f32 height;          // meters, of the drawn body
    Facing facing;       // last direction moved in; kept while idle
    Vec2 collision_dim;  // meters; ground footprint centered on pos, what collides
    u32 high_index;      // ref to high entity, zero means not high freq
    bool collides;       // blocks other colliding entities, and is blocked by them
};

struct HighEntity {
    Vec2 pos;       // meters from camera pos
    Vec2 vel;       // m/s
    u32 low_index;  // ref to low entity
};

// A view of one entity, built on demand. Never keep one across make_entity_low
// or set_camera: they can move another entity into `high`'s slot.
struct Entity {
    u32 low_index;     // reference to low entity
    LowEntity* low;    // low entity ptr, null means not found or out of bounds index
    HighEntity* high;  // high entity ptr, null if not high (or low is null)
};

// Result of try_move. t is the fraction of the requested delta that was
// travelled (1 when nothing was in the way), and new_pos is where that left
// the entity. On a block, wall_normal is the unit outward normal of the face
// hit first, of a wall or an entity; it's always axis-aligned.
struct MoveResult {
    bool blocked;
    f32 t;
    WorldPosition new_pos;
    Vec2 wall_normal;
};

// Walls become entities: about 46 per screen (a 17x9 border less its doors),
// so ~4,600 for the 100 generated screens, plus players. At 52 bytes per
// LowEntity, plus the world's chunk hash (4096 * 104 bytes), GameState comes
// to ~3.8 MB of the 64 MB main storage.
inline constexpr u32 k_max_entities = 1u << 16;
// The camera area (see in_camera_area) holds exactly 3x3 rooms' worth of tiles,
// 51x27, wherever the camera is. A room's walls are 17 * 2 + 7 * 2 = 48 tiles,
// so the area holds at most 9 * 48 = 432 walls. Doors remove 2 walls each (one
// from each room); stairs add 1 entity per room that has them. Plus players,
// enemies and the reserved slot 0. make_entity_high asserts if this runs out.
inline constexpr u32 k_max_high_entities = 512;

// Always the first allocation in Storage::main.
struct GameState {
    Arena world_arena;         // rest of Storage::main after GameState and bitmaps: world chunks, entity blocks
    WorldPosition camera_pos;  // world point drawn at the center of the screen
    CameraMode camera_mode;    // what camera_pos eases toward; ActionDown toggles it
    Vec2 camera_vel;           // meters per second, of the easing spring
    f32 debug_zoom;            // render scale; < 1 zooms out to inspect the map
    bool debug_show_chunks;    // outline the world chunks; ActionLeft toggles it
    // Entity indices. Slot 0 is reserved and never used, so 0 means "none".
    u32 camera_entity_index;                             // who the camera tracks, low entity index
    u32 player_index_for_controller[k_max_controllers];  // set when Start joins, low entity indexes
    LowEntity low_entities[k_max_entities];
    u32 low_entity_count;  // slots handed out, counting the reserved 0
    HighEntity high_entities[k_max_high_entities];
    u32 high_entity_count;  // slots in use, counting the reserved 0
    World world;
    LoadedBitmap background;
    LoadedBitmap tree;
    LoadedBitmap hero[static_cast<u32>(Facing::Count)];
};
static_assert(ArenaType<GameState>);

}  // namespace hh
