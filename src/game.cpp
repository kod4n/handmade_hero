#include "game.h"
#include <cmath>
#include "platform.h"
#include "render.h"
#include "world.h"
#include "vec.h"
#include "random.h"
#include "world.cpp"
#include "entity.cpp"
#include "render.cpp"
#include "asset.cpp"

namespace hh {

static void generate_world(GameState& state);

// Center of the room (one screen of tiles) that pos is in.
// Rooms are laid out in tiles (see generate_world), so this goes through the
// tile pos is in.
static WorldPosition room_center(const World& world, const WorldPosition& pos) {
    const Vec3i tile = tile_from_world_pos(world, pos);
    const Vec3i room_corner = {
        .x = floor_div(tile.x, k_screen_tile_cols) * k_screen_tile_cols,
        .y = floor_div(tile.y, k_screen_tile_rows) * k_screen_tile_rows,
        .z = tile.z,
    };
    const Vec2 half_room_in_tiles = {
        .x = 0.5f * k_screen_tile_cols,
        .y = 0.5f * k_screen_tile_rows,
    };
    return world_pos_from_tile(world, room_corner, world.tile_side_in_meters * half_room_in_tiles);
}

// Hero sprite layout, in bitmap pixels (see make_hero in tools/make_bitmaps.py):
// a 48x60 body whose feet touch (24, 60), over a 32x8 shadow ellipse centered
// on the feet. Bitmaps are drawn 1:1, so a bitmap pixel is a screen pixel.
inline constexpr Vec2 k_hero_feet_px = {24.0f, 60.0f};
inline constexpr Vec2 k_hero_body_px = {48.0f, 60.0f};
inline constexpr Vec2 k_hero_shadow_px = {32.0f, 8.0f};
inline constexpr f32 k_meters_per_pixel = k_tile_side_in_meters / k_tile_side_in_pixels;

// Tree sprite layout, in bitmap pixels (see the trees in tools/make_bitmaps.py):
// 96x128, with the trunk base, also the center of its shadow, at (48, 120).
inline constexpr Vec2 k_tree_base_px = {48.0f, 120.0f};

// Where new players appear: the middle of tile (1, 3) in the first room.
static WorldPosition player_spawn_pos(const World& world) {
    return world_pos_from_tile(world, {.x = 8, .y = 4, .z = 0});
}

// Adds a player at the spawn point and returns its low index, or 0 if out of
// low slots. It becomes high on the next set_camera.
static u32 add_player(GameState& state) {
    const u32 low_index = add_entity(state, EntityType::Hero, player_spawn_pos(state.world));
    Entity entity = get_entity(state, low_index);
    if (!entity.low) {
        return 0;
    }
    entity.low->facing = Facing::Front;
    // Sized from the sprite: the body is 1.12 x 1.4 m, and the footprint is
    // its shadow, so walls stop the hero where the shadow meets them.
    entity.low->width = k_meters_per_pixel * k_hero_body_px.x;
    entity.low->height = k_meters_per_pixel * k_hero_body_px.y;
    entity.low->collision_dim = k_meters_per_pixel * k_hero_shadow_px;
    entity.low->collides = true;

    // The first player to join gets the camera.
    if (state.camera_entity_index == 0) {
        state.camera_entity_index = low_index;
    }
    return low_index;
}

// Half the size, in meters, of the area around the camera whose entities are
// kept high: a room plus a margin, so the player isn't demoted while the
// camera lags behind it in a doorway or in Follow mode.
static Vec2 camera_area_half_size(const World& world) {
    constexpr f32 tile_scale = 3.0f;
    const Vec2 tile_area = tile_scale * Vec2{k_screen_tile_cols, k_screen_tile_rows};
    return 0.5f * world.tile_side_in_meters * tile_area;
}

// Whether a point rel (meters from the camera) is in that area. Half-open,
// like a tile, so it holds exactly 3x3 rooms' worth of tile centers (51x27)
// wherever the camera is; a closed box would take in an extra row and column
// when the camera sits exactly on a tile corner.
static bool in_camera_area(const World& world, Vec2 rel) {
    const Vec2 half_size = camera_area_half_size(world);
    return -half_size.x <= rel.x && rel.x < half_size.x && -half_size.y <= rel.y && rel.y < half_size.y;
}

// The only place camera_pos changes. High positions are relative to the
// camera, so they're shifted by its move; then entities that left the camera
// area or aren't on its level are demoted, and ones that entered it are
// promoted, found through the world chunks around the camera. Checking the
// level per entity covers both the camera changing level and an entity
// taking stairs on its own; the followed player, who
// changes level along with the camera, stays high and keeps its velocity.
// world_pos_diff ignores z, so the shift is right across a level change too.
static void set_camera(GameState& state, const WorldPosition& new_pos) {
    const Vec2 camera_delta = world_pos_diff(state.world, new_pos, state.camera_pos);
    // Backwards: make_entity_low moves the last high entity into the freed
    // slot, and going down from the end means that one was already checked.
    for (u32 high_index = state.high_entity_count - 1; high_index > 0; high_index--) {
        HighEntity& high_entity = state.high_entities[high_index];
        const LowEntity& low_entity = state.low_entities[high_entity.low_index];
        high_entity.pos -= camera_delta;
        if (low_entity.pos.chunk.z != new_pos.chunk.z || !in_camera_area(state.world, high_entity.pos)) {
            make_entity_low(state, high_entity.low_index);
        }
    }

    state.camera_pos = new_pos;

    // Promote from the chunks the camera area overlaps, on the camera's
    // level, rather than from every low entity: the cost follows what's near
    // the camera, not the size of the world. The corners' chunks bound it;
    // in_camera_area then trims the entities of the edge chunks that are
    // outside it.
    World& world = state.world;
    const Vec2 half_size = camera_area_half_size(world);
    const ChunkPosition min_chunk = get_chunk_position(world_pos_offset(world, new_pos, -half_size));
    const ChunkPosition max_chunk = get_chunk_position(world_pos_offset(world, new_pos, half_size));
    for (i32 chunk_y = min_chunk.chunk.y; chunk_y <= max_chunk.chunk.y; chunk_y++) {
        for (i32 chunk_x = min_chunk.chunk.x; chunk_x <= max_chunk.chunk.x; chunk_x++) {
            const ChunkPosition pos = {.chunk = {.x = chunk_x, .y = chunk_y, .z = new_pos.chunk.z}};
            const WorldChunk* chunk = get_world_chunk(world, pos);
            if (!chunk) {
                continue;  // nothing was ever put there
            }
            for (const WorldEntityBlock* block = &chunk->first_block; block; block = block->next) {
                for (u32 i = 0; i < block->entity_count; i++) {
                    const u32 low_index = block->low_entity_index[i];
                    const LowEntity& low_entity = state.low_entities[low_index];
                    if (low_entity.high_index == 0
                        && in_camera_area(world, world_pos_diff(world, low_entity.pos, new_pos))) {
                        make_entity_high(state, low_index);
                    }
                }
            }
        }
    }
}

// Moves an entity for one frame. input_dir is the stick or keys (capped to length 1 here)
// speed is the top speed it leads to, in m/s.
static void move_player(GameState& state, u32 low_index, f32 dt, Vec2 input_dir, f32 speed) {
    Entity entity = get_entity(state, low_index);
    if (!entity.high) {
        return;  // only high entities should be simulated, exit early
    }

    // Face the dominant axis of the input; with no input, keep the last
    // facing. On an exact tie (a keyboard diagonal), keep the current
    // facing if it's one of the two, so it doesn't flicker.
    if (input_dir.x != 0.0f || input_dir.y != 0.0f) {
        const Facing horizontal = input_dir.x > 0.0f ? Facing::Right : Facing::Left;
        const Facing vertical = input_dir.y > 0.0f ? Facing::Back : Facing::Front;
        const f32 ax = fabsf(input_dir.x);
        const f32 ay = fabsf(input_dir.y);
        if (ax > ay) {
            entity.low->facing = horizontal;
        } else if (ay > ax) {
            entity.low->facing = vertical;
        } else if (entity.low->facing != horizontal && entity.low->facing != vertical) {
            entity.low->facing = horizontal;
        }
    }

    // A keyboard diagonal is {1, 1}, length sqrt(2), so it would move
    // ~41% faster than a single direction. Cap the input at length 1.
    // Only longer inputs are scaled: a partly tilted stick keeps its
    // smaller magnitude, so it still moves slower.
    Vec2 accel = input_dir;
    const f32 input_len_sq = length_sq(accel);
    if (input_len_sq > 1.0f) {
        accel *= 1.0f / sqrtf(input_len_sq);
    }

    // Input sets acceleration, and drag proportional to velocity opposes
    // it. Velocity levels off where they cancel, at accel / drag, so
    // accel = speed * drag makes speed the top speed. A higher drag reaches
    // top speed and stops sooner (time constant 1 / drag, ~0.125 s here).
    constexpr f32 drag = 8.0f;  // 1/s
    accel *= speed * drag;
    accel -= drag * entity.high->vel;

    // Constant-acceleration motion over the frame:
    //   p' = (0.5 * a * t^2) + (v * t) + p
    //   v' = v + (a * t)
    Vec2 delta = 0.5f * accel * square(dt) + entity.high->vel * dt;
    Vec2 new_vel = entity.high->vel + dt * accel;

    // Search in t: travel as much of the move as fits before the first
    // wall or other entity. The entity collides as its collision_dim
    // footprint, centered on its position (its feet).
    const WorldPosition old_pos = entity.low->pos;
    MoveResult move = try_move(state, entity, old_pos, delta);
    if (move.blocked) {
        // Glide: drop the into-wall part of the velocity and of the rest
        // of this frame's move, keeping only the part along the wall,
        // and search again from the wall. Head-on input leaves nothing
        // to glide with, so the entity just stops against the wall;
        // diagonal input slides. Wall friction slows the glide on top of
        // the usual drag: it levels off at
        // accel_along_wall / (drag + wall_friction), about half the free
        // speed along the wall here. exp keeps it frame-rate independent.
        constexpr f32 wall_friction = 8.0f;  // 1/s
        const f32 glide = expf(-wall_friction * dt);
        const Vec2 n = move.wall_normal;
        new_vel = glide * (new_vel - dot(new_vel, n) * n);
        Vec2 rest = (1.0f - move.t) * delta;
        rest = glide * (rest - dot(rest, n) * n);
        move = try_move(state, entity, move.new_pos, rest);
        if (move.blocked) {
            // A second wall (e.g. a corner): stop moving into it too.
            // Normals are axis-aligned, so this keeps the first removal.
            const Vec2 n2 = move.wall_normal;
            new_vel -= dot(new_vel, n2) * n2;
        }
    }
    entity.high->vel = new_vel;

    // Stairs (entities) trigger only when stepping onto them; see
    // stairs_level_change. No demote here: set_camera demotes it if the
    // camera doesn't follow it to the new level.
    WorldPosition new_pos = move.new_pos;
    new_pos.chunk.z += stairs_level_change(state, old_pos, new_pos);
    entity.high->pos = world_pos_diff(state.world, new_pos, state.camera_pos);
    set_entity_pos(state, low_index, new_pos);
}

extern "C" void game_sound(AudioBuffer& audio, AudioState& state) {
    const f32 phase_step = 2.0f * k_pi * state.tone_hz / static_cast<f32>(audio.samples_per_second);

    for (AudioFrame& frame : audio.frames) {
        f32 sine = sinf(state.t_sine);
        i16 sample = static_cast<i16>(sine * state.tone_volume);
        frame = {.left = sample, .right = sample};

        // Wrap per frame: one buffer can advance the phase by several periods.
        state.t_sine += phase_step;
        if (state.t_sine >= 2.0f * k_pi) {
            state.t_sine -= 2.0f * k_pi;
        }
    }
}

extern "C" void game_render(
    Storage& storage,
    ScreenBuffer& buffer,
    Input& input,
    [[maybe_unused]] AudioState& audio_state
) {
    if (!storage.is_initialized) {
        Arena arena = Arena::make(storage.main, storage.main_size);
        GameState* state = arena.push<GameState>();
#if DEV
        // Generated by tools/make_bitmaps.py.
        state->background = load_bmp(arena, storage.dev_read_file, storage.dev_free_file, "background.bmp");
        state->tree = load_bmp(arena, storage.dev_read_file, storage.dev_free_file, "tree_00.bmp");
        constexpr const char* hero_files[] = {
            "hero_front.bmp",
            "hero_back.bmp",
            "hero_left.bmp",
            "hero_right.bmp",
        };
        static_assert(std::size(hero_files) == static_cast<u32>(Facing::Count));
        for (u32 i = 0; i < std::size(hero_files); i++) {
            state->hero[i] = load_bmp(arena, storage.dev_read_file, storage.dev_free_file, hero_files[i]);
        }
#endif
        state->world_arena = arena;
        state->debug_zoom = 1.0f;

        // Slot 0 stays unused so index 0 can mean "no entity".
        state->low_entity_count = 1;
        state->high_entity_count = 1;

        World& world = state->world;
        init_world(world, k_tile_side_in_meters, k_tile_side_in_pixels);

        // The keyboard player starts in the game; gamepads join with Start.
        // Every platform puts the keyboard in controllers[0].
        constexpr u32 keyboard_controller = 0;
        state->player_index_for_controller[keyboard_controller] = add_player(*state);

        // Before the first set_camera, so the walls around the start are
        // promoted with the player.
        generate_world(*state);

        // Start already framing the first room instead of easing in to it.
        state->camera_mode = CameraMode::Room;
        set_camera(*state, room_center(world, player_spawn_pos(world)));

        storage.is_initialized = true;
    }
    GameState* state = static_cast<GameState*>(storage.main);
    World& world = state->world;

    for (u32 controller_index = 0; controller_index < std::size(input.controllers); controller_index++) {
        ControllerInput& controller = input.controllers[controller_index];
        if (!controller.is_connected) {
            continue;
        }

        // Debug zoom: left shoulder (Q) zooms out, right shoulder (E) zooms in.
        auto pressed = [&](Action a) {
            const ActionState& s = input_action(controller, a);
            return s.ended_down && s.half_transition_count > 0;
        };
        constexpr f32 min_zoom = 1.0f / 16.0f;
        if (pressed(Action::LeftShoulder)) {
            state->debug_zoom = std::clamp(state->debug_zoom * 0.5f, min_zoom, 1.0f);
        }
        if (pressed(Action::RightShoulder)) {
            state->debug_zoom = std::clamp(state->debug_zoom * 2.0f, min_zoom, 1.0f);
        }
        // ActionDown (down arrow) switches between framing the room and
        // following the player.
        if (pressed(Action::ActionDown)) {
            state->camera_mode = state->camera_mode == CameraMode::Room ? CameraMode::Follow : CameraMode::Room;
        }
        // ActionLeft (left arrow) toggles the world chunk outlines.
        if (pressed(Action::ActionLeft)) {
            state->debug_show_chunks = !state->debug_show_chunks;
        }

        // Each controller drives its own player. One that has none yet
        // joins by pressing Start (C), which spawns a new player.
        u32& player_index = state->player_index_for_controller[controller_index];
        if (!player_index) {
            if (pressed(Action::Start)) {
                player_index = add_player(*state);
            }
            continue;
        }

        f32 speed = 6.0f;  // top speed, meters per second
        Vec2 input_dir = {};
        if (controller.is_analog) {
            input_dir = controller.stick_avg;
        } else {  // mkb
            if (input_action(controller, Action::ActionUp).ended_down) {
                speed *= 2;
            }
            if (input_action(controller, Action::MoveLeft).ended_down) {
                input_dir.x = -1.0f;
            }
            if (input_action(controller, Action::MoveRight).ended_down) {
                input_dir.x = 1.0f;
            }
            if (input_action(controller, Action::MoveUp).ended_down) {
                input_dir.y = 1.0f;
            }
            if (input_action(controller, Action::MoveDown).ended_down) {
                input_dir.y = -1.0f;
            }
        }
        move_player(*state, player_index, input.frame_dt, input_dir, speed);
    }

    // Ease the camera toward its target: the followed player's room, or the
    // player. Entering a new room moves the target, so the camera scrolls
    // over to it. Until someone joins, it stays put.
    //
    // A critically damped spring: unlike moving a fixed fraction of the gap
    // each frame, which starts at full speed, it speeds up and slows down
    // smoothly, and never overshoots. This is the spring's exact solution
    // over dt, so it's stable and frame-rate independent at any dt:
    //   x' = (x + (v + w x) dt) e^(-w dt)
    //   v' = (v - w (v + w x) dt) e^(-w dt)
    // where x is the camera's offset from the target.
    const Entity camera_entity = get_entity(*state, state->camera_entity_index);
    if (camera_entity.low) {
        const LowEntity& low = *camera_entity.low;
        constexpr f32 camera_omega = 10.0f;  // 1/s, higher = tighter; settles in about 6.6 / omega s
        const WorldPosition target = state->camera_mode == CameraMode::Room ? room_center(world, low.pos) : low.pos;
        const f32 dt = input.frame_dt;
        const Vec2 x = world_pos_diff(world, state->camera_pos, target);
        const Vec2 temp = dt * (state->camera_vel + camera_omega * x);
        const f32 decay = expf(-camera_omega * dt);
        state->camera_vel = decay * (state->camera_vel - camera_omega * temp);
        const Vec2 new_x = decay * (x + temp);
        const Vec2 step = new_x - x;

        WorldPosition new_camera = world_pos_offset(world, state->camera_pos, step);
        new_camera.chunk.z = low.pos.chunk.z;
        set_camera(*state, new_camera);
    }

    // The floor: the screen-space backdrop, or plain gray where there's
    // none (bitmaps are only loaded in DEV builds). Everything on it, walls
    // and stairs included, is an entity, drawn below.
    if (state->background.pixels) {
        draw_bitmap(buffer, state->background, Vec2{});
    } else {
        render_rect(buffer, {}, buffer.size_vec(), gray_value(0.5f));
    }

    const WorldPosition& camera = state->camera_pos;
    const f32 m2p = world.meters_to_pixels * state->debug_zoom;
    // Meters to pixels per axis. y is negated: world y points up, but the
    // pixel buffer is top-down.
    const Vec2 world_to_screen = {.x = m2p, .y = -m2p};
    // The camera point lands here on screen.
    const Vec2 screen_center = 0.5f * buffer.size_vec();

    // Screen position of world point p.
    auto on_screen = [&](const WorldPosition& p) {
        return screen_center + hadamard(world_to_screen, world_pos_diff(world, p, camera));
    };
    // Screen position of the bottom-left corner of absolute tile (x, y) on the
    // camera's level. Every tile-aligned edge goes through this, so neighbors
    // share bit-identical edges: computing one from its own tile's center
    // instead differs by float error (1.4 m isn't exact), and when that
    // straddles a rounding boundary it leaves a 1px seam.
    auto tile_corner_on_screen = [&](i32 x, i32 y) {
        return on_screen(world_pos_from_tile(world, {.x = x, .y = y, .z = camera.chunk.z}, {}));
    };
    // Screen rect of the tile holding p, for entities that fill a tile
    // exactly (walls, stairs).
    struct TileRect {
        Vec2 min;
        Vec2 max;
    };
    auto tile_rect_on_screen = [&](const WorldPosition& p) {
        const Vec3i tile = tile_from_world_pos(world, p);
        const Vec2 bottom_left = tile_corner_on_screen(tile.x, tile.y);
        const Vec2 top_right = tile_corner_on_screen(tile.x + 1, tile.y + 1);
        return TileRect{.min = {bottom_left.x, top_right.y}, .max = {top_right.x, bottom_left.y}};
    };

    // Only high entities are drawn: they're the ones near the camera, and
    // always on its level. Their pos is already relative to the camera.
    //
    // In layers, back to front, so nothing on the ground covers a hero
    // whatever order the high array is in: stairs, then walls, then heroes.
    // (Once art has height, so heroes can be behind things, this becomes a
    // sort by y.)
    constexpr u32 layer_count = 3;
    auto layer_of = [](EntityType type) -> u32 {
        switch (type) {
        case EntityType::StairsUp:
        case EntityType::StairsDown:
            return 0;
        case EntityType::Wall:
            return 1;
        case EntityType::Hero:
            return 2;
        case EntityType::None:
            break;
        }
        return layer_count;  // not drawn
    };
    // Walls white; stairs green going up, blue going down.
    auto tile_entity_color = [](EntityType type) {
        switch (type) {
        case EntityType::StairsUp:
            return Color{.r = 0.3f, .g = 0.8f, .b = 0.3f};
        case EntityType::StairsDown:
            return Color{.r = 0.2f, .g = 0.5f, .b = 0.8f};
        case EntityType::Wall:
        case EntityType::Hero:
        case EntityType::None:
            break;
        }
        return gray_value(1.0f);
    };

    // Zoomed out, the screen shows more than the camera area, where nothing
    // is high. Draw the low walls and stairs on this level there too, dimmed,
    // so the map stays visible and it's clear what isn't being simulated.
    // That's every low entity, so only on zoomed-out (debug) frames.
    const bool zoomed_out = state->debug_zoom < 1.0f;
    if (zoomed_out) {
        for (u32 low_index = 1; low_index < state->low_entity_count; low_index++) {
            const LowEntity& entity = state->low_entities[low_index];
            const bool tile_entity = entity.type == EntityType::Wall || entity.type == EntityType::StairsUp
                                     || entity.type == EntityType::StairsDown;
            if (!tile_entity || entity.high_index != 0 || entity.pos.chunk.z != camera.chunk.z) {
                continue;
            }
            const TileRect rect = tile_rect_on_screen(entity.pos);
            const Color c = tile_entity_color(entity.type);
            constexpr f32 dim = 0.45f;
            render_rect(buffer, rect.min, rect.max, Color{.r = dim * c.r, .g = dim * c.g, .b = dim * c.b});
        }
    }

    for (u32 layer = 0; layer < layer_count; layer++) {
        for (u32 high_index = 1; high_index < state->high_entity_count; high_index++) {
            const HighEntity& high = state->high_entities[high_index];
            const LowEntity& entity = state->low_entities[high.low_index];
            if (layer_of(entity.type) != layer) {
                continue;
            }

            const Vec2 ground_pos = screen_center + hadamard(world_to_screen, high.pos);
            switch (entity.type) {
            case EntityType::Hero: {
                const LoadedBitmap& hero = state->hero[static_cast<u32>(entity.facing)];
                if (hero.pixels) {
                    // pos is the feet, which are also the shadow's (and footprint's) center.
                    draw_bitmap(buffer, hero, ground_pos - k_hero_feet_px);
                } else {
                    const Vec2 dim = {.x = entity.width, .y = entity.height};
                    const Vec2 origin = ground_pos - m2p * Vec2{0.5f * entity.width, entity.height};
                    constexpr Color player_color = {.r = 1.0f, .g = 1.0f, .b = 0.0f};
                    render_rect(buffer, origin, origin + m2p * dim, player_color);
                }

                // Debug: the footprint try_move collides with, centered on
                // pos, on top so it stays visible. It's symmetric, so the y
                // flip doesn't change which corner is min.
                if (k_dev_mode) {
                    const Vec2 half_collision = 0.5f * m2p * entity.collision_dim;
                    constexpr Color collision_color = {.r = 1.0f, .g = 0.0f, .b = 1.0f};
                    render_rect_outline(
                        buffer,
                        ground_pos - half_collision,
                        ground_pos + half_collision,
                        2.0f,
                        collision_color
                    );
                }
                break;
            }
            // Walls and stairs fill their tile exactly (add_tile_entity), so
            // their rects are drawn from its shared corners rather than from
            // pos, or neighbors could leave 1px seams. A wall's tree is
            // drawn from pos instead, the tile center, which its trunk base
            // stands on, like the hero's feet.
            case EntityType::Wall: {
                const LoadedBitmap& tree = state->tree;
                if (tree.pixels) {
                    draw_bitmap(buffer, tree, ground_pos - k_tree_base_px);
                } else {
                    const TileRect rect = tile_rect_on_screen(entity.pos);
                    render_rect(buffer, rect.min, rect.max, tile_entity_color(entity.type));
                }
                break;
            }
            case EntityType::StairsUp:
            case EntityType::StairsDown: {
                const TileRect rect = tile_rect_on_screen(entity.pos);
                render_rect(buffer, rect.min, rect.max, tile_entity_color(entity.type));
                break;
            }
            case EntityType::None:
                break;
            }
        }
    }

    // Debug: the world chunk grid over the whole screen, 1px lines. The lines
    // through the origin (chunk 0's left and bottom edges) get their own
    // color. A chunk's edges are its first tile's, through
    // tile_corner_on_screen, so they land exactly on tile edges.
    if (state->debug_show_chunks) {
        const f32 chunk_px = m2p * world.chunk_side_in_meters;
        // Chunks from the camera's to the screen edge, plus one for the
        // camera's offset within its chunk.
        const i32 cols = static_cast<i32>(ceilf(screen_center.x / chunk_px)) + 1;
        const i32 rows = static_cast<i32>(ceilf(screen_center.y / chunk_px)) + 1;
        const f32 width = buffer.size_vec().x;
        const f32 height = buffer.size_vec().y;
        constexpr Color chunk_color = {.r = 0.3f, .g = 0.85f, .b = 1.0f};
        constexpr Color origin_color = {.r = 1.0f, .g = 0.3f, .b = 0.8f};
        constexpr f32 half = 0.5f;  // pixels

        for (i32 cx = camera.chunk.x - cols; cx <= camera.chunk.x + cols; cx++) {
            const f32 x = tile_corner_on_screen(cx * k_tiles_per_chunk, 0).x;
            render_rect(buffer, {x - half, 0.0f}, {x + half, height}, cx == 0 ? origin_color : chunk_color);
        }
        for (i32 cy = camera.chunk.y - rows; cy <= camera.chunk.y + rows; cy++) {
            const f32 y = tile_corner_on_screen(0, cy * k_tiles_per_chunk).y;
            render_rect(buffer, {0.0f, y - half}, {width, y + half}, cy == 0 ? origin_color : chunk_color);
        }
    }

    // Zoomed out: outline the camera area, the edge of what's simulated. It's
    // centered on the camera, so on the screen center.
    if (zoomed_out) {
        const Vec2 half = m2p * camera_area_half_size(world);
        const Vec2 area_min = screen_center - half;
        const Vec2 area_max = screen_center + half;
        constexpr f32 thickness = 2.0f;  // pixels
        constexpr Color outline_color = {.r = 1.0f, .g = 0.8f, .b = 0.0f};
        render_rect_outline(buffer, area_min, area_max, thickness, outline_color);
    }
}

// Generate a path of walled screens across two levels (z 0 and 1),
// starting at screen (0, 0) on level 0, the middle of the coordinate space.
// Each screen leaves through a door on one of its four edges, or through
// stairs to the same screen on the other level, chosen from the random
// table. The next screen opens the matching door on the opposite edge, or
// the opposite stairs in the same spot. Row 0 is the bottom of a screen.
//
// The path never enters a screen it already made: only exits into unvisited
// screens are candidates. (That also rules out taking stairs straight back.)
// A path can box itself in, with every neighbor visited; it then ends there,
// short of screen_count.
//
// Everything it makes is an entity, one per tile: walls (add_wall) and
// stairs (add_stairs), each filed in its world chunk. Outside the
// screens there are no entities, so nothing there blocks; that's fine because
// every screen is walled in, with doors only between consecutive screens on
// the path, and the last screen has no exit.
static void generate_world(GameState& state) {
    constexpr u32 screen_count = 100;
    constexpr i32 door_col = k_screen_tile_cols / 2;
    constexpr i32 door_row = k_screen_tile_rows / 2;
    constexpr i32 stairs_col = k_screen_tile_cols / 2 + 4;
    constexpr i32 stairs_row = k_screen_tile_rows / 2 + 2;

    // How a screen is left (or, for the next screen, how it was entered).
    enum class Exit : u8 { None, Right, Left, Up, Down, Stairs };
    // The screen an exit leads to, and the exit it arrives through there.
    auto step = [](Vec3i screen, Exit exit) {
        switch (exit) {
        case Exit::Right:
            return screen + Vec3i{1, 0, 0};
        case Exit::Left:
            return screen + Vec3i{-1, 0, 0};
        case Exit::Up:
            return screen + Vec3i{0, 1, 0};
        case Exit::Down:
            return screen + Vec3i{0, -1, 0};
        case Exit::Stairs:
            return Vec3i{screen.x, screen.y, 1 - screen.z};
        case Exit::None:
            break;
        }
        return screen;
    };
    auto opposite = [](Exit exit) {
        switch (exit) {
        case Exit::Right:
            return Exit::Left;
        case Exit::Left:
            return Exit::Right;
        case Exit::Up:
            return Exit::Down;
        case Exit::Down:
            return Exit::Up;
        case Exit::Stairs:
            return Exit::Stairs;
        case Exit::None:
            break;
        }
        return Exit::None;
    };

    Vec3i visited[screen_count];
    u32 visited_count = 0;
    auto is_visited = [&](Vec3i screen) {
        for (u32 i = 0; i < visited_count; i++) {
            if (visited[i] == screen) {
                return true;
            }
        }
        return false;
    };

    RandomSeries series = {};
    Vec3i screen = {};
    Exit entrance = Exit::None;
    for (u32 screen_index = 0; screen_index < screen_count; screen_index++) {
        visited[visited_count++] = screen;

        // The last screen has no exit: past it is ungenerated space, which
        // has no wall entities, so an open door or stairs there would lead
        // into the void.
        Exit exit = Exit::None;
        if (screen_index != screen_count - 1) {
            Exit candidates[5];
            u32 candidate_count = 0;
            for (Exit e : {Exit::Right, Exit::Left, Exit::Up, Exit::Down, Exit::Stairs}) {
                if (!is_visited(step(screen, e))) {
                    candidates[candidate_count++] = e;
                }
            }
            if (candidate_count > 0) {
                exit = candidates[random_choice(series, candidate_count)];
            }
        }

        auto has_door = [&](Exit side) { return entrance == side || exit == side; };
        const bool door_left = has_door(Exit::Left);
        const bool door_right = has_door(Exit::Right);
        const bool door_bottom = has_door(Exit::Down);
        const bool door_top = has_door(Exit::Up);
        // Stairs up from level 0, down from level 1, whichever way they're used.
        const bool has_stairs = has_door(Exit::Stairs);
        const bool stairs_up = screen.z == 0;

        for (i32 row = 0; row < k_screen_tile_rows; row++) {
            for (i32 col = 0; col < k_screen_tile_cols; col++) {
                bool wall = row == 0 || row == k_screen_tile_rows - 1 || col == 0 || col == k_screen_tile_cols - 1;
                if ((col == 0 && door_left) || (col == k_screen_tile_cols - 1 && door_right)) {
                    wall = wall && row != door_row;
                }
                if ((row == 0 && door_bottom) || (row == k_screen_tile_rows - 1 && door_top)) {
                    wall = wall && col != door_col;
                }
                const i32 abs_tile_x = screen.x * k_screen_tile_cols + col;
                const i32 abs_tile_y = screen.y * k_screen_tile_rows + row;
                // The stairs spot is inside the room, so never a wall.
                if (has_stairs && col == stairs_col && row == stairs_row) {
                    add_stairs(state, stairs_up, abs_tile_x, abs_tile_y, screen.z);
                } else if (wall) {
                    add_wall(state, abs_tile_x, abs_tile_y, screen.z);
                }
            }
        }

        if (exit == Exit::None) {
            break;
        }
        screen = step(screen, exit);
        entrance = opposite(exit);
    }
}

// Catch signature drift between the exported functions and the types the
// platform casts GetProcAddress results to.
static_assert(std::is_same_v<decltype(game_sound), GameSound>);
static_assert(std::is_same_v<decltype(game_render), GameRender>);

}  // namespace hh
