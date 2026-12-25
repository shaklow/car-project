#ifndef MINE_STATE_H
#define MINE_STATE_H

#include <stdint.h>

#define MINE_MAX_WIDTH 32
#define MINE_MAX_HEIGHT 32
#define MINE_MAX_CELLS (MINE_MAX_WIDTH * MINE_MAX_HEIGHT)
#define MINE_MAX_ENEMIES 32

typedef enum {
    MINE_FLOOR = 0,
    MINE_SOIL = 1,
    MINE_ROCK = 2
} MineTerrain;

typedef enum {
    MINE_NORTH = 0,
    MINE_EAST = 1,
    MINE_SOUTH = 2,
    MINE_WEST = 3,
    MINE_WAIT = 4,
    MINE_SHIELD = 5,
    MINE_BEACON = 6,
    MINE_YIELD = 7,
    MINE_SHOVEL = 8,
    MINE_BOMB = 9,
    MINE_DRILL = 10
} MineAction;

typedef struct {
    int16_t x;
    int16_t y;
} MineCell;

typedef struct {
    MineCell cell;
    /* Supply an estimated next cell, or repeat cell when prediction is unknown. */
    MineCell predicted_cell;
    uint32_t arrival_ms;
} MineEnemy;

typedef struct {
    uint16_t width;
    uint16_t height;
    /* Active cells are packed row-major at y * width + x. */
    uint8_t terrain[MINE_MAX_CELLS];
    uint8_t gems[MINE_MAX_CELLS];
    MineCell player;
    uint8_t facing;
    uint8_t centered;
    uint8_t protected_now;
    uint8_t enemies_stunned;
    uint8_t running;
    uint8_t enemy_count;
    uint16_t shield_count;
    uint16_t beacon_count;
    uint32_t command_horizon_ms;
    MineEnemy enemies[MINE_MAX_ENEMIES];
    uint16_t bomb_count;
    uint16_t drill_count;
    uint8_t shovel_ready;
    uint8_t bomb_active;
    MineCell bomb_cell;
    uint8_t rolling;
    /* Zero when the remaining game time is unknown. */
    uint32_t time_left_ms;
    uint32_t quarter_turn_ms;
    uint32_t stun_remaining_ms;
} MineState;

#endif
