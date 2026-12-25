#ifndef MINE_PLANNER_H
#define MINE_PLANNER_H

#include "mine_state.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    MINE_PLAN_OK = 0,
    MINE_PLAN_NO_TARGET = 1,
    MINE_PLAN_UNREACHABLE = 2,
    MINE_PLAN_INVALID = 3
} MinePlanStatus;

typedef struct {
    float x, y;
    float vx, vy;
} MineMotionSample;

/* Positions and radii use the same units. Velocity is per observation interval,
 * and lookahead is the number of intervals to check from the latest observation. */
int mine_shield_threat(MineMotionSample player, MineMotionSample enemy,
                       float contact_radius, float lookahead);

typedef struct {
    uint8_t action;
    uint8_t status;
    uint16_t route_length;
    uint32_t cost;
    /* Starts at the next cell and ends at the selected gem. */
    MineCell route[MINE_MAX_CELLS];
    /* Number of straight cells to the next stop for a directional action. */
    uint16_t stop_after;
    /* Aim for MINE_SHOVEL, using the same cardinal values as facing. */
    uint8_t shovel_facing;
} MinePlan;

/* Caller-owned scratch space. Keep this off the small RT-Thread task stack. */
typedef struct {
    uint32_t distance[MINE_MAX_CELLS];
    uint16_t cost[MINE_MAX_CELLS];
    uint16_t parent[MINE_MAX_CELLS];
    uint16_t heap[MINE_MAX_CELLS];
    int16_t heap_position[MINE_MAX_CELLS];
    uint8_t closed[MINE_MAX_CELLS];
    uint16_t heap_count;
    uint16_t goal;
} MinePlanner;

#define MINE_TRANSIT_OPTIONS 3
#define MINE_TRANSIT_FEATURES 14
#define MINE_TRANSIT_HIDDEN 24
#define MINE_TRANSIT_WEIGHTS (MINE_TRANSIT_HIDDEN * (MINE_TRANSIT_FEATURES + 2) + 1)

typedef enum {
    MINE_TRANSIT_ADVANCE = 0,
    MINE_TRANSIT_YIELD = 1,
    MINE_TRANSIT_DETOUR = 2,
    MINE_TRANSIT_BASELINE = 3
} MineTransitKind;

typedef struct {
    float value[MINE_TRANSIT_FEATURES];
} MineTransitFeatures;

/*
 * Pure C99. No heap allocation, operating-system calls or hardware dependencies.
 * Each simultaneous caller needs its own MinePlanner and MinePlan.
 * Invalid input clears result to WAIT and returns MINE_PLAN_INVALID.
 */
MinePlanStatus mine_planner_plan(const MineState *state, MinePlanner *planner, MinePlan *result);

/* Route to one walkable cell. The target may be a gem, gold, or empty terrain. */
MinePlanStatus mine_planner_plan_to(const MineState *state, MinePlanner *planner, MineCell target,
                                   MinePlan *result);

/* Prepare all route costs once. Use the same unchanged state for subsequent queries. */
MinePlanStatus mine_planner_prepare_routes(const MineState *state, MinePlanner *planner);
MinePlanStatus mine_planner_prepared_to(const MineState *state, MinePlanner *planner, MineCell target,
                                       MinePlan *result);

#define MINE_TARGET_LEGACY_FEATURES 11
#define MINE_TARGET_FEATURES 20
#define MINE_TARGET_MAX_HIDDEN 128

typedef struct {
    const uint8_t *gold;
    const uint8_t *crates;
    const MineMotionSample *enemies; /* cells and cells/second */
    float seconds_left;
    float speed;                    /* cells/second */
    float maximum_speed;            /* cells/second */
    uint8_t health;
    uint8_t has_shovel;
} MineTargetContext;

typedef struct {
    uint16_t inputs;
    uint16_t hidden1;
    uint16_t hidden2;
    const float *weights; /* one row per unit with bias last, layer by layer */
} MineTargetModel;

/* The first MINE_TARGET_LEGACY_FEATURES retain the original feature order. */
int mine_target_features(const MineState *state, const MinePlan *route, const MineTargetContext *context,
                         float features[MINE_TARGET_FEATURES]);
float mine_target_score(const MineTargetModel *model, const float *features);
int mine_target_best(const MineTargetModel *model, const float *features, uint16_t count);

/* Pick an adjacent contact for an active shield with one crystal remaining,
 * or return MINE_WAIT. Use observed positions and velocities in cells and cells/second.
 * Pass zero shield time during post-contact grace. */
MineAction mine_shield_contact(const MineState *state, const MinePlan *primary,
                               const MineMotionSample *enemies, uint32_t shield_ms, float contact_radius);

#define MINE_SHIELD_FEATURES 12

/* Encode the eligible contact's benefit inputs from the same observation. */
MineAction mine_shield_model_option(const MineState *state, const MinePlan *primary,
                                    const MineTargetContext *context, uint32_t shield_ms,
                                    float contact_radius, float features[MINE_SHIELD_FEATURES]);

#define MINE_SHOVEL_FEATURES 12

/* Inspect an existing legal shot and return the same route with its C non-shovel action. */
int mine_shovel_option(const MineState *state, MinePlanner *planner, const MinePlan *shot,
                      const MineMotionSample *enemies, float player_x, float player_y, uint8_t health,
                      MinePlan *continuation, float features[MINE_SHOVEL_FEATURES]);
int mine_shovel_should_throw(const MineTargetModel *model, const float features[MINE_SHOVEL_FEATURES], float margin);

typedef enum {
    MINE_SHOVEL_ON_ROUTE = 0,
    MINE_SHOVEL_ADJACENT = 1,
    MINE_SHOVEL_OFF_ROUTE = 2
} MineShovelSetupMode;

/* Select a one-cell firing position using observed motion in cells and cells/second.
 * Writes a single movement plan on success. The caller replans and checks the
 * normal shovel action on arrival. Do not alias primary and setup. */
int mine_shovel_setup(const MineState *state, const MinePlan *primary,
                      const MineMotionSample *enemies, MineShovelSetupMode mode, MinePlan *setup);

#define MINE_SUPPLY_FEATURES 15

/* recognized_tool is MINE_WAIT until the first-person classifier has a result. */
int mine_supply_features(const MineState *state, const MinePlan *mineral, const MinePlan *supply,
                         const MineTargetContext *context, uint8_t recognized_tool,
                         float features[MINE_SUPPLY_FEATURES]);
int mine_supply_best(const MineTargetModel *model, const float *features, uint16_t count, float minimum_gain);

/* Enemy samples are in cells and cells/second, in the same order as state->enemies.
 * Returns a bit per available choice. Detour goes to the same target as primary.
 * The caller supplies separate primary and detour buffers. */
uint8_t mine_transit_options(const MineState *state, MinePlanner *planner, const MinePlan *primary,
                             const MineMotionSample *samples, float speed, uint8_t health, uint8_t waits,
                             MinePlan *detour, MineTransitFeatures features[MINE_TRANSIT_OPTIONS]);

/* Hidden weights, one row per unit with bias last, then output weights and bias. */
float mine_transit_score(const MineTransitFeatures *features, const float weights[MINE_TRANSIT_WEIGHTS]);

/* Keep the baseline when its equivalent candidate is absent or improvement is at most margin. */
MineTransitKind mine_transit_select(const MineTransitFeatures features[MINE_TRANSIT_OPTIONS],
                                    uint8_t available, MineTransitKind baseline,
                                    const float weights[MINE_TRANSIT_WEIGHTS], float margin);

#ifdef __cplusplus
}
#endif

#endif
