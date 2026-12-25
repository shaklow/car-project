#include "mine_planner.h"

#include <stddef.h>
#include <string.h>

#define MINE_NO_NODE UINT16_MAX
#define MINE_INFINITY UINT32_MAX
#define BOMB_RANGE 3
#define BOMB_CELLS (1 + 4 * BOMB_RANGE)
#define BOMB_ESCAPE_MS 1900

static const int16_t direction_x[4] = {0, 1, 0, -1};
static const int16_t direction_y[4] = {-1, 0, 1, 0};

int mine_shield_threat(MineMotionSample player, MineMotionSample enemy,
                       float contact_radius, float lookahead)
{
    float x = enemy.x - player.x;
    float y = enemy.y - player.y;
    float vx = enemy.vx - player.vx;
    float vy = enemy.vy - player.vy;
    float speed_sq = vx * vx + vy * vy;
    float approach = -(x * vx + y * vy);
    if (approach > 0.0f && lookahead > 0.0f) {
        float closest = approach < speed_sq * lookahead ? approach / speed_sq : lookahead;
        x += closest * vx;
        y += closest * vy;
    }
    return x * x + y * y <= contact_radius * contact_radius;
}

static uint16_t gap(MineCell first, MineCell second)
{
    int x = first.x - second.x;
    int y = first.y - second.y;
    return (uint16_t)((x < 0 ? -x : x) + (y < 0 ? -y : y));
}

static int inside(const MineState *state, MineCell cell)
{
    return cell.x >= 0 && cell.y >= 0 && cell.x < state->width && cell.y < state->height;
}

static uint16_t node_at(const MineState *state, MineCell cell)
{
    return (uint16_t)(cell.y * state->width + cell.x);
}

static MineCell cell_at(const MineState *state, uint16_t node)
{
    MineCell cell;
    cell.x = (int16_t)(node % state->width);
    cell.y = (int16_t)(node / state->width);
    return cell;
}

static MineCell neighbor(MineCell cell, uint8_t direction)
{
    cell.x = (int16_t)(cell.x + direction_x[direction]);
    cell.y = (int16_t)(cell.y + direction_y[direction]);
    return cell;
}

static uint8_t quarter_turns(uint8_t from, uint8_t to)
{
    uint8_t turns = (uint8_t)((to + 4 - from) % 4);
    return turns > 2 ? (uint8_t)(4 - turns) : turns;
}

static int valid_state(const MineState *state)
{
    uint16_t index;
    uint16_t count;
    if (state == NULL || state->width == 0 || state->width > MINE_MAX_WIDTH ||
        state->height == 0 || state->height > MINE_MAX_HEIGHT ||
        state->facing > MINE_WEST || state->enemy_count > MINE_MAX_ENEMIES) {
        return 0;
    }
    if (!inside(state, state->player)) {
        return 0;
    }
    if (state->bomb_active && !inside(state, state->bomb_cell)) {
        return 0;
    }
    count = (uint16_t)(state->width * state->height);
    for (index = 0; index < count; ++index) {
        if (state->terrain[index] > MINE_ROCK || state->gems[index] > 1) {
            return 0;
        }
    }
    if (state->terrain[node_at(state, state->player)] == MINE_ROCK) {
        return 0;
    }
    for (index = 0; index < state->enemy_count; ++index) {
        if (!inside(state, state->enemies[index].cell) ||
            !inside(state, state->enemies[index].predicted_cell)) {
            return 0;
        }
    }
    return 1;
}

static void build_costs(const MineState *state, MinePlanner *planner)
{
    static const uint16_t risk[3] = {18, 5, 1};
    uint16_t count = (uint16_t)(state->width * state->height);
    uint16_t index;
    for (index = 0; index < count; ++index) {
        uint16_t enemy_index;
        MineCell cell = cell_at(state, index);
        planner->cost[index] = (uint16_t)(1 + (state->terrain[index] == MINE_SOIL));
        for (enemy_index = 0; enemy_index < state->enemy_count; ++enemy_index) {
            const MineEnemy *enemy = &state->enemies[enemy_index];
            uint16_t current_gap = gap(cell, enemy->cell);
            uint16_t predicted_gap = gap(cell, enemy->predicted_cell);
            uint16_t nearest = current_gap < predicted_gap ? current_gap : predicted_gap;
            if (nearest < 3) {
                planner->cost[index] = (uint16_t)(planner->cost[index] + risk[nearest]);
            }
        }
    }
}

static int precedes(const MineState *state, const MinePlanner *planner, uint16_t first, uint16_t second)
{
    MineCell first_cell = cell_at(state, first);
    MineCell second_cell = cell_at(state, second);
    uint32_t first_score = planner->distance[first];
    uint32_t second_score = planner->distance[second];
    if (planner->goal != MINE_NO_NODE) {
        MineCell goal = cell_at(state, planner->goal);
        first_score += gap(first_cell, goal);
        second_score += gap(second_cell, goal);
    }
    if (first_score != second_score) {
        return first_score < second_score;
    }
    if (planner->distance[first] != planner->distance[second]) {
        return planner->distance[first] < planner->distance[second];
    }
    if (first_cell.x != second_cell.x) {
        return first_cell.x < second_cell.x;
    }
    return first_cell.y < second_cell.y;
}

static void heap_set(MinePlanner *planner, uint16_t position, uint16_t node)
{
    planner->heap[position] = node;
    planner->heap_position[node] = (int16_t)position;
}

static void heap_offer(const MineState *state, MinePlanner *planner, uint16_t node)
{
    uint16_t position;
    if (planner->heap_position[node] < 0) {
        position = planner->heap_count++;
    } else {
        position = (uint16_t)planner->heap_position[node];
    }
    while (position > 0) {
        uint16_t parent = (uint16_t)((position - 1) / 2);
        uint16_t other = planner->heap[parent];
        if (!precedes(state, planner, node, other)) {
            break;
        }
        heap_set(planner, position, other);
        position = parent;
    }
    heap_set(planner, position, node);
}

static uint16_t heap_take(const MineState *state, MinePlanner *planner)
{
    uint16_t result = planner->heap[0];
    uint16_t last = planner->heap[--planner->heap_count];
    uint16_t position = 0;
    planner->heap_position[result] = -1;
    if (planner->heap_count == 0) {
        return result;
    }
    while (2 * position + 1 < planner->heap_count) {
        uint16_t child = (uint16_t)(2 * position + 1);
        if (child + 1 < planner->heap_count &&
            precedes(state, planner, planner->heap[child + 1], planner->heap[child])) {
            ++child;
        }
        if (!precedes(state, planner, planner->heap[child], last)) {
            break;
        }
        heap_set(planner, position, planner->heap[child]);
        position = child;
    }
    heap_set(planner, position, last);
    return result;
}

static uint32_t search(const MineState *state, MinePlanner *planner, uint16_t goal, uint16_t excluded)
{
    uint16_t count = (uint16_t)(state->width * state->height);
    uint16_t index;
    uint16_t start = node_at(state, state->player);
    planner->heap_count = 0;
    planner->goal = goal;
    for (index = 0; index < count; ++index) {
        planner->distance[index] = MINE_INFINITY;
        planner->parent[index] = MINE_NO_NODE;
        planner->heap_position[index] = -1;
        planner->closed[index] = 0;
    }
    planner->distance[start] = 0;
    heap_offer(state, planner, start);
    while (planner->heap_count > 0) {
        uint16_t current = heap_take(state, planner);
        MineCell cell = cell_at(state, current);
        uint8_t direction;
        if (current == goal) {
            return planner->distance[current];
        }
        planner->closed[current] = 1;
        for (direction = 0; direction < 4; ++direction) {
            MineCell next;
            uint16_t node;
            uint32_t cost;
            next.x = (int16_t)(cell.x + direction_x[direction]);
            next.y = (int16_t)(cell.y + direction_y[direction]);
            if (!inside(state, next)) {
                continue;
            }
            node = node_at(state, next);
            if (node == excluded || state->terrain[node] == MINE_ROCK || planner->closed[node]) {
                continue;
            }
            cost = planner->distance[current] + planner->cost[node];
            if (cost < planner->distance[node]) {
                planner->distance[node] = cost;
                planner->parent[node] = current;
                heap_offer(state, planner, node);
            }
        }
    }
    return MINE_INFINITY;
}

static void save_route(const MineState *state, const MinePlanner *planner, uint16_t goal, MinePlan *result)
{
    uint16_t start = node_at(state, state->player);
    uint16_t node = goal;
    uint16_t length = 0;
    uint16_t index;
    for (; node != start; node = planner->parent[node]) {
        ++length;
    }
    result->route_length = length;
    node = goal;
    for (index = length; index > 0; --index) {
        result->route[index - 1] = cell_at(state, node);
        node = planner->parent[node];
    }
}

static int in_blast(const MineState *state, MineCell bomb, MineCell cell)
{
    int dx = cell.x - bomb.x;
    int dy = cell.y - bomb.y;
    uint16_t steps = gap(bomb, cell);
    if ((dx != 0 && dy != 0) || steps > BOMB_RANGE) {
        return 0;
    }
    while (steps-- > 0) {
        bomb.x = (int16_t)(bomb.x + (dx > 0) - (dx < 0));
        bomb.y = (int16_t)(bomb.y + (dy > 0) - (dy < 0));
        if (state->terrain[node_at(state, bomb)] == MINE_ROCK) {
            return 0;
        }
    }
    return 1;
}

/* Search only the cross affected by a blast, then stop at the first exit. */
static uint8_t blast_escape(const MineState *state, MineCell bomb, uint8_t preferred, uint8_t *steps,
                            uint16_t *straight, uint8_t *turns)
{
    struct EscapeCell {
        MineCell cell;
        uint8_t first_direction;
        uint8_t distance;
        uint8_t straight;
        uint8_t heading;
        uint8_t turns;
    } queue[BOMB_CELLS];
    uint8_t head;
    uint8_t tail = 1;
    queue[0].cell = state->player;
    queue[0].first_direction = MINE_WAIT;
    queue[0].distance = 0;
    queue[0].straight = 0;
    queue[0].heading = state->facing;
    queue[0].turns = 0;
    *steps = 0;
    for (head = 0; head < tail; ++head) {
        uint8_t turn;
        for (turn = 0; turn < 4; ++turn) {
            uint8_t direction = (uint8_t)((preferred + turn) % 4);
            uint8_t first = head == 0 ? direction : queue[head].first_direction;
            uint8_t prefix = queue[head].straight;
            uint8_t turns_so_far = (uint8_t)(queue[head].turns + quarter_turns(queue[head].heading, direction));
            MineCell next = neighbor(queue[head].cell, direction);
            uint8_t seen;
            if (!inside(state, next) || state->terrain[node_at(state, next)] == MINE_ROCK) {
                continue;
            }
            if (direction == first && prefix == queue[head].distance) {
                ++prefix;
            }
            if (!in_blast(state, bomb, next)) {
                *steps = (uint8_t)(queue[head].distance + 1);
                *straight = prefix;
                *turns = turns_so_far;
                return first;
            }
            for (seen = 0; seen < tail && gap(queue[seen].cell, next) != 0; ++seen) {
            }
            if (seen == tail && tail < BOMB_CELLS) {
                queue[tail].cell = next;
                queue[tail].first_direction = first;
                queue[tail].distance = (uint8_t)(queue[head].distance + 1);
                queue[tail].straight = prefix;
                queue[tail].heading = direction;
                queue[tail].turns = turns_so_far;
                ++tail;
            }
        }
    }
    return MINE_WAIT;
}

static int arriving(const MineState *state, const MineEnemy *enemy, MineCell cell)
{
    return !state->enemies_stunned && enemy->arrival_ms <= state->command_horizon_ms &&
        gap(cell, enemy->predicted_cell) == 0;
}

static int occupied_soon(const MineState *state, MineCell cell)
{
    uint16_t index;
    for (index = 0; index < state->enemy_count; ++index) {
        const MineEnemy *enemy = &state->enemies[index];
        if (gap(cell, enemy->cell) == 0 || arriving(state, enemy, cell)) {
            return 1;
        }
    }
    return 0;
}

static uint8_t side_step(const MineState *state, const MinePlanner *planner, uint8_t fallback)
{
    uint8_t direction;
    uint8_t best = fallback;
    uint16_t best_cost = UINT16_MAX;
    for (direction = 0; direction < 4; ++direction) {
        MineCell cell = neighbor(state->player, direction);
        uint16_t node;
        if (!inside(state, cell)) {
            continue;
        }
        node = node_at(state, cell);
        if (state->terrain[node] == MINE_ROCK || planner->cost[node] >= best_cost ||
            (state->bomb_active && in_blast(state, state->bomb_cell, cell)) || occupied_soon(state, cell)) {
            continue;
        }
        best_cost = planner->cost[node];
        best = direction;
    }
    return best;
}

static uint16_t shovel_flight_ms(const MineState *state, uint8_t heading)
{
    MineCell cell = state->player;
    uint8_t step;
    uint64_t aiming_ms = (uint64_t)state->quarter_turn_ms * quarter_turns(state->facing, heading);
    for (step = 1; step <= 4; ++step) {
        uint16_t index;
        cell = neighbor(cell, heading);
        if (!inside(state, cell) || state->terrain[node_at(state, cell)] != MINE_FLOOR) {
            break;
        }
        for (index = 0; index < state->enemy_count; ++index) {
            const MineEnemy *enemy = &state->enemies[index];
            int next_dx = enemy->predicted_cell.x - state->player.x;
            int next_dy = enemy->predicted_cell.y - state->player.y;
            uint16_t flight = (uint16_t)(100 * step);
            int projected = next_dx * direction_x[heading] + next_dy * direction_y[heading];
            if (gap(cell, enemy->cell) != 0) {
                continue;
            }
            if (state->enemies_stunned) {
                if (!state->stun_remaining_ms || aiming_ms + flight <= state->stun_remaining_ms) {
                    return flight;
                }
                continue;
            }
            if (next_dx * direction_y[heading] != next_dy * direction_x[heading] || projected < 0) {
                continue;
            }
            if (projected < step) {
                flight = (uint16_t)(85 * step);
            } else if (projected > step) {
                flight = (uint16_t)(125 * step);
            }
            /* Near targets are still hittable around a grid crossing. Farther
               out, require the observed segment to cover most of the flight. */
            if ((step <= 2 && aiming_ms == 0) || aiming_ms + flight <= (uint64_t)enemy->arrival_ms + 100) {
                return flight;
            }
        }
    }
    return 0;
}

static int aim_shovel(const MineState *state, MinePlan *route)
{
    uint8_t turn;
    uint8_t best = state->facing;
    uint64_t impact = UINT64_MAX;
    uint8_t directions = state->rolling ? 1 : 4;
    for (turn = 0; turn < directions; ++turn) {
        uint8_t heading = (uint8_t)((state->facing + turn) % 4);
        uint16_t estimate = shovel_flight_ms(state, heading);
        uint64_t delay = (uint64_t)state->quarter_turn_ms * quarter_turns(state->facing, heading) + estimate;
        if (estimate != 0 && delay < impact) {
            best = heading;
            impact = delay;
        }
    }
    if (impact == UINT64_MAX) {
        return 0;
    }
    if (state->time_left_ms != 0) {
        if (state->time_left_ms <= impact + 100) {
            return 0;
        }
        if (!state->rolling && state->command_horizon_ms != 0 &&
            (state->time_left_ms - 100 - (uint64_t)state->quarter_turn_ms * quarter_turns(state->facing, best)) /
                state->command_horizon_ms < route->route_length) {
            return 0;
        }
    }
    route->shovel_facing = best;
    return 1;
}

static int drill_target(const MineState *state, const MinePlan *route, uint8_t direction)
{
    MineCell cell = state->player;
    uint8_t step;
    uint8_t soil = 0;
    for (step = 0; step < 3 && step < route->route_length; ++step) {
        cell = neighbor(cell, direction);
        if (gap(cell, route->route[step]) != 0) {
            break;
        }
        soil += state->terrain[node_at(state, cell)] == MINE_SOIL;
    }
    return soil >= 2;
}

static uint8_t choose_action(const MineState *state, const MinePlanner *planner, MinePlan *route, int allow_shovel)
{
    MineCell player = state->player;
    MineCell next = route->route[0];
    uint8_t direction;
    uint16_t index;
    int occupied = 0;
    int incoming = 0;
    int danger_here = 0;
    int crossing = 0;
    int chased = 0;
    int bomb_target = 0;
    for (direction = 0; direction < 4 && gap(neighbor(player, direction), next) != 0; ++direction) {
    }
    if (direction == 4) {
        return MINE_WAIT;
    }
    for (index = 0; index < state->enemy_count; ++index) {
        const MineEnemy *enemy = &state->enemies[index];
        int on_next = gap(next, enemy->cell) == 0;
        int enters_next = arriving(state, enemy, next);
        int closes = !state->enemies_stunned &&
            gap(player, enemy->predicted_cell) < gap(player, enemy->cell);
        occupied |= on_next;
        incoming |= enters_next;
        danger_here |= gap(player, enemy->cell) == 0 || arriving(state, enemy, player);
        chased |= closes && gap(player, enemy->cell) <= 3;
        crossing |= !state->enemies_stunned &&
            ((on_next && gap(next, enemy->predicted_cell) != 0 &&
              gap(player, enemy->predicted_cell) != 0) ||
             (enters_next && !on_next && ((player.x == next.x) != (enemy->cell.x == next.x))));
        bomb_target |= state->bomb_count && !state->bomb_active &&
            (closes || state->enemies_stunned) && in_blast(state, player, enemy->cell);
    }
    if (state->bomb_active) {
        if (in_blast(state, state->bomb_cell, player)) {
            uint8_t steps;
            uint8_t turns;
            uint8_t escape = blast_escape(state, state->bomb_cell, direction, &steps, &route->stop_after, &turns);
            if (steps > 0) {
                return escape;
            }
        } else if (in_blast(state, state->bomb_cell, next)) {
            return danger_here ? side_step(state, planner, MINE_YIELD) : MINE_YIELD;
        }
    }
    if (!state->protected_now && crossing && !danger_here) {
        return MINE_YIELD;
    }
    if (allow_shovel && state->shovel_ready && !danger_here && aim_shovel(state, route)) {
        return MINE_SHOVEL;
    }
    if (!state->protected_now && (occupied || incoming || danger_here)) {
        if (state->shield_count) {
            return MINE_SHIELD;
        }
        if (state->beacon_count && !state->enemies_stunned && !occupied) {
            return MINE_BEACON;
        }
        if (occupied || incoming) {
            return side_step(state, planner, direction);
        }
    }
    if (bomb_target && !danger_here && !occupied && !incoming && route->route_length > 2) {
        uint8_t steps;
        uint8_t turns;
        uint16_t straight;
        (void)blast_escape(state, player, direction, &steps, &straight, &turns);
        if (steps > 0 && state->command_horizon_ms > 0 &&
            (uint64_t)state->command_horizon_ms * steps + (uint64_t)state->quarter_turn_ms * turns <= BOMB_ESCAPE_MS) {
            return MINE_BOMB;
        }
    }
    if (state->drill_count && direction == state->facing && !danger_here && !chased &&
        drill_target(state, route, direction)) {
        return MINE_DRILL;
    }
    return direction;
}

static uint16_t straight_limit(const MineState *state, const MinePlan *route, uint8_t heading)
{
    MineCell cell = state->player;
    uint16_t length;
    for (length = 0; length < route->route_length; ++length) {
        cell = neighbor(cell, heading);
        if (gap(cell, route->route[length]) != 0) {
            break;
        }
        if (length > 0 && ((state->bomb_active && in_blast(state, state->bomb_cell, cell)) ||
            (!state->protected_now && occupied_soon(state, cell)))) {
            break;
        }
    }
    return length > 0 ? length : 1;
}

static void consider_goal(const MineState *state, MinePlanner *planner, uint16_t goal, MinePlan *result)
{
    if (state->terrain[goal] != MINE_ROCK) {
        uint32_t cost = search(state, planner, goal, MINE_NO_NODE);
        if (cost > 0 && cost < MINE_INFINITY && (result->route_length == 0 || cost < result->cost)) {
            save_route(state, planner, goal, result);
            result->cost = cost;
        }
    }
}

static void finish_route(const MineState *state, const MinePlanner *planner, MinePlan *result, int allow_shovel)
{
    result->action = choose_action(state, planner, result, allow_shovel);
    if (result->action < 4 && result->stop_after == 0) {
        result->stop_after = straight_limit(state, result, result->action);
    } else if (result->action == MINE_SHOVEL && state->rolling) {
        result->stop_after = straight_limit(state, result, state->facing);
    }
    result->status = MINE_PLAN_OK;
}

static MinePlanStatus plan_routes(const MineState *state, MinePlanner *planner, const MineCell *target,
                                  MinePlan *result)
{
    uint16_t x;
    uint16_t y;
    int targets = 0;
    if (result == NULL) {
        return MINE_PLAN_INVALID;
    }
    memset(result, 0, sizeof(*result));
    result->action = MINE_WAIT;
    result->status = MINE_PLAN_INVALID;
    if (planner == NULL || !valid_state(state) || (target != NULL && !inside(state, *target))) {
        return MINE_PLAN_INVALID;
    }
    result->status = MINE_PLAN_NO_TARGET;
    if (!state->running) {
        return MINE_PLAN_NO_TARGET;
    }
    if (!state->centered) {
        result->action = state->facing;
        result->status = MINE_PLAN_OK;
        return MINE_PLAN_OK;
    }
    build_costs(state, planner);
    if (target != NULL) {
        targets = gap(state->player, *target) > 0;
        if (targets) {
            consider_goal(state, planner, node_at(state, *target), result);
        }
    } else {
        for (x = 0; x < state->width; ++x) {
            for (y = 0; y < state->height; ++y) {
                uint16_t goal = (uint16_t)(y * state->width + x);
                if (state->gems[goal]) {
                    targets = 1;
                    consider_goal(state, planner, goal, result);
                }
            }
        }
    }
    if (result->route_length > 0) {
        finish_route(state, planner, result, 1);
    } else if (targets) {
        result->status = MINE_PLAN_UNREACHABLE;
    }
    return (MinePlanStatus)result->status;
}

MinePlanStatus mine_planner_plan(const MineState *state, MinePlanner *planner, MinePlan *result)
{
    return plan_routes(state, planner, NULL, result);
}

MinePlanStatus mine_planner_plan_to(const MineState *state, MinePlanner *planner, MineCell target,
                                   MinePlan *result)
{
    return plan_routes(state, planner, &target, result);
}

MinePlanStatus mine_planner_prepare_routes(const MineState *state, MinePlanner *planner)
{
    if (planner == NULL) {
        return MINE_PLAN_INVALID;
    }
    planner->goal = 0;
    if (!valid_state(state)) {
        return MINE_PLAN_INVALID;
    }
    if (!state->running || !state->centered) {
        return MINE_PLAN_NO_TARGET;
    }
    build_costs(state, planner);
    (void)search(state, planner, MINE_NO_NODE, MINE_NO_NODE);
    return MINE_PLAN_OK;
}

MinePlanStatus mine_planner_prepared_to(const MineState *state, MinePlanner *planner, MineCell target,
                                       MinePlan *result)
{
    uint16_t goal;
    uint16_t node;
    uint16_t start;
    if (result == NULL) {
        return MINE_PLAN_INVALID;
    }
    memset(result, 0, sizeof(*result));
    result->action = MINE_WAIT;
    result->status = MINE_PLAN_INVALID;
    if (state == NULL || planner == NULL || planner->goal != MINE_NO_NODE || !inside(state, target)) {
        return MINE_PLAN_INVALID;
    }
    goal = node_at(state, target);
    start = node_at(state, state->player);
    if (goal == start) {
        result->status = MINE_PLAN_NO_TARGET;
        return MINE_PLAN_NO_TARGET;
    }
    if (planner->distance[goal] == MINE_INFINITY) {
        result->status = MINE_PLAN_UNREACHABLE;
        return MINE_PLAN_UNREACHABLE;
    }
    /* On an optimal route, all eligible predecessors have the same source cost.
       Match A* discovery order by distance to the target, then x and y. */
    for (node = goal; node != start; node = planner->parent[node]) {
        MineCell cell = cell_at(state, node);
        MineCell best = {MINE_MAX_WIDTH, MINE_MAX_HEIGHT};
        uint16_t best_gap = UINT16_MAX;
        uint32_t cost = planner->distance[node] - planner->cost[node];
        uint8_t direction;
        for (direction = 0; direction < 4; ++direction) {
            MineCell previous = neighbor(cell, direction);
            if (inside(state, previous) && planner->distance[node_at(state, previous)] == cost) {
                uint16_t closeness = gap(previous, target);
                if (closeness < best_gap || (closeness == best_gap &&
                    (previous.x < best.x || (previous.x == best.x && previous.y < best.y)))) {
                    best = previous;
                    best_gap = closeness;
                }
            }
        }
        if (best_gap == UINT16_MAX) {
            return MINE_PLAN_INVALID;
        }
        planner->parent[node] = node_at(state, best);
    }
    save_route(state, planner, goal, result);
    result->cost = planner->distance[goal];
    finish_route(state, planner, result, 1);
    return MINE_PLAN_OK;
}
static uint8_t route_heading(MineCell from, MineCell to)
{
    uint8_t heading;
    for (heading = 0; heading < 4 && gap(neighbor(from, heading), to) != 0; ++heading) {
    }
    return heading;
}

static int shield_lane_contact(const MineState *state, const MineMotionSample *enemies,
                               uint8_t heading, float turn, float travel, float radius, float *contact_seconds)
{
    MineMotionSample waiting = {state->player.x, state->player.y, 0.0f, 0.0f};
    MineMotionSample moving = {waiting.x, waiting.y, direction_x[heading] / travel, direction_y[heading] / travel};
    uint8_t index, nearby = 0;
    int contact = 0;
    int isolate = contact_seconds != NULL;
    for (index = 0; index < state->enemy_count; ++index) {
        MineMotionSample enemy = enemies[index];
        float clearance = radius * 2.5f;
        int near_turn = mine_shield_threat(waiting, enemy, isolate ? clearance : radius, turn);
        enemy.x += enemy.vx * turn;
        enemy.y += enemy.vy * turn;
        int on_step = mine_shield_threat(moving, enemy, radius, travel);
        contact |= on_step || (!isolate && near_turn);
        if (isolate && (near_turn || mine_shield_threat(moving, enemy, clearance, travel)) && ++nearby > 1) {
            return 0;
        }
        if (isolate && on_step) {
            float low = 0.0f, high = travel;
            uint8_t probe;
            for (probe = 0; probe < 6; ++probe) {
                float middle = (low + high) * 0.5f;
                if (mine_shield_threat(moving, enemy, radius, middle)) {
                    high = middle;
                } else {
                    low = middle;
                }
            }
            *contact_seconds = turn + high;
        }
    }
    return contact;
}

static MineAction mine_shield_contact_option(const MineState *state, const MinePlan *primary,
                                      const MineMotionSample *enemies, uint32_t shield_ms,
                                      float contact_radius, float *contact_seconds)
{
    uint8_t heading;
    uint64_t best_turn = UINT64_MAX;
    MineAction selected = MINE_WAIT;
    float travel;
    if (shield_ms == 0 || enemies == NULL || primary == NULL ||
        primary->action >= 4 || primary->route_length <= 1 || primary->route_length > MINE_MAX_CELLS ||
        !(contact_radius > 0.0f && contact_radius < 1.0f) ||
        !valid_state(state) || !state->running || !state->centered || !state->protected_now ||
        state->rolling || state->bomb_active || !state->enemy_count || !state->command_horizon_ms ||
        route_heading(state->player, primary->route[0]) != primary->action ||
        state->time_left_ms <= 1200u + (uint64_t)state->command_horizon_ms * primary->route_length) {
        return MINE_WAIT;
    }
    travel = state->command_horizon_ms / 1000.0f;
    if (shield_lane_contact(state, enemies, primary->action,
                            quarter_turns(state->facing, primary->action) * (state->quarter_turn_ms / 1000.0f),
                            travel, contact_radius, NULL)) {
        return MINE_WAIT;
    }
    for (heading = 0; heading < 4; ++heading) {
        MineCell stand = neighbor(state->player, heading);
        uint64_t turn = (uint64_t)state->quarter_turn_ms * quarter_turns(state->facing, heading);
        uint64_t duration = turn + state->command_horizon_ms;
        float estimated_contact;
        if (heading == primary->action || turn >= best_turn || duration > 850 ||
            shield_ms <= duration + 150 || !inside(state, stand) ||
            state->terrain[node_at(state, stand)] != MINE_FLOOR ||
            (state->enemies_stunned && duration >= state->stun_remaining_ms)) {
            continue;
        }
        if (shield_lane_contact(state, enemies, heading, turn / 1000.0f, travel, contact_radius * 0.75f, &estimated_contact)) {
            best_turn = turn;
            if (contact_seconds != NULL) {
                *contact_seconds = estimated_contact;
            }
            selected = (MineAction)heading;
        }
    }
    return selected;
}

MineAction mine_shield_contact(const MineState *state, const MinePlan *primary,
                               const MineMotionSample *enemies, uint32_t shield_ms, float contact_radius)
{
    uint16_t cell, crystals = 0;
    if (shield_ms > 2000 || !valid_state(state)) {
        return MINE_WAIT;
    }
    /* Earlier enemies can still yield points after the player collects a tool. */
    for (cell = 0; cell < state->width * state->height; ++cell) {
        crystals += state->gems[cell];
        if (crystals > 1) {
            return MINE_WAIT;
        }
    }
    return crystals == 1 ? mine_shield_contact_option(state, primary, enemies, shield_ms, contact_radius, NULL)
                         : MINE_WAIT;
}

MineAction mine_shield_model_option(const MineState *state, const MinePlan *primary,
                                    const MineTargetContext *context, uint32_t shield_ms,
                                    float contact_radius, float features[MINE_SHIELD_FEATURES])
{
    MineAction direction;
    uint16_t index, crystals = 0, crates = 0;
    float contact_seconds;
    if (context == NULL || features == NULL) {
        return MINE_WAIT;
    }
    direction = mine_shield_contact_option(state, primary, context->enemies, shield_ms, contact_radius, &contact_seconds);
    if (direction == MINE_WAIT) {
        return direction;
    }
    for (index = 0; index < state->width * state->height; ++index) {
        crystals += state->gems[index];
    }
    if (context->crates != NULL) {
        for (index = 0; index < primary->route_length; ++index) {
            MineCell cell = primary->route[index];
            crates += inside(state, cell) && context->crates[node_at(state, cell)];
        }
    }
    features[0] = shield_ms / 10000.0f;
    features[1] = contact_seconds;
    features[2] = (state->command_horizon_ms +
        (uint64_t)state->quarter_turn_ms * quarter_turns(state->facing, direction)) / 1000.0f;
    features[3] = crystals / 12.0f;
    features[4] = context->seconds_left / 60.0f;
    features[5] = context->health / 3.0f;
    features[6] = state->enemy_count / 12.0f;
    features[7] = context->has_shovel != 0;
    features[8] = state->bomb_count != 0;
    features[9] = crates / 4.0f;
    features[10] = primary->route_length / 32.0f;
    features[11] = primary->cost > primary->route_length ? (primary->cost - primary->route_length) / 100.0f : 0.0f;
    return direction;
}

static float exposure(const MineMotionSample *samples, uint8_t count, float x, float y, float time)
{
    float highest = 0.0f;
    uint8_t index;
    if (time > 0.5f) {
        time = 0.5f;
    }
    for (index = 0; index < count; ++index) {
        float dx = samples[index].x + samples[index].vx * time - x;
        float dy = samples[index].y + samples[index].vy * time - y;
        float risk = 1.0f - (dx * dx + dy * dy) / (1.25f * 1.25f);
        if (risk > highest) {
            highest = risk;
        }
    }
    return highest;
}

int mine_shovel_option(const MineState *state, MinePlanner *planner, const MinePlan *shot,
                      const MineMotionSample *enemies, float player_x, float player_y, uint8_t health,
                      MinePlan *continuation, float features[MINE_SHOVEL_FEATURES])
{
    uint8_t heading;
    float turn;
    float peak = 0.0f;
    float impact = 0.0f;
    uint8_t step;
    if (planner == NULL || shot == NULL || enemies == NULL || continuation == NULL || continuation == shot ||
        features == NULL || !valid_state(state) || !state->running || !state->centered ||
        !state->shovel_ready || state->enemy_count == 0 || state->bomb_active ||
        shot->action != MINE_SHOVEL || shot->shovel_facing >= 4 ||
        shot->route_length == 0 || shot->route_length > MINE_MAX_CELLS ||
        !(player_x >= 0.0f && player_x < state->width && player_y >= 0.0f && player_y < state->height) ||
        (state->rolling && shot->shovel_facing != state->facing)) {
        return 0;
    }
    heading = shot->shovel_facing;
    build_costs(state, planner);
    *continuation = *shot;
    continuation->stop_after = 0;
    continuation->shovel_facing = 0;
    finish_route(state, planner, continuation, 0);
    if (continuation->action >= 4 && continuation->action != MINE_SHIELD && continuation->action != MINE_BEACON) {
        return 0;
    }
    turn = quarter_turns(state->facing, heading) * state->quarter_turn_ms / 1000.0f;
    for (step = 1; step <= 24; ++step) {
        float length = 0.25f * step;
        float x = player_x + direction_x[heading] * length;
        float y = player_y + direction_y[heading] * length;
        MineCell cell = {(int16_t)(x + 0.5f), (int16_t)(y + 0.5f)};
        float time = turn + length / 10.0f;
        float risk;
        if (x < 0.0f || y < 0.0f || !inside(state, cell) || state->terrain[node_at(state, cell)] != MINE_FLOOR) {
            break;
        }
        risk = exposure(enemies, state->enemy_count, x, y, time);
        if (risk > peak) {
            peak = risk;
            impact = time;
        }
    }
    features[0] = peak;
    features[1] = impact;
    features[2] = turn;
    features[3] = continuation->action < 4 ?
        quarter_turns(state->facing, continuation->action) * state->quarter_turn_ms / 1000.0f : 0.0f;
    features[4] = state->rolling != 0;
    features[5] = shot->route_length / 32.0f;
    features[6] = exposure(enemies, state->enemy_count, shot->route[0].x, shot->route[0].y,
                           state->command_horizon_ms / 1000.0f);
    features[7] = health / 3.0f;
    features[8] = state->protected_now != 0;
    features[9] = state->time_left_ms / 60000.0f;
    features[10] = state->enemy_count / 12.0f;
    features[11] = continuation->action >= 4;
    return 1;
}

static float setup_shot_score(const MineState *state, const MineMotionSample *samples,
                              MineCell stand, uint8_t heading, float aim_at)
{
    float best = 0.0f;
    uint8_t step;
    for (step = 1; step <= 16; ++step) {
        float length = step * 0.25f;
        float x = stand.x + length * direction_x[heading];
        float y = stand.y + length * direction_y[heading];
        float time = aim_at + length / 10.0f;
        uint8_t index;
        MineCell cell = {(int16_t)(x + 0.5f), (int16_t)(y + 0.5f)};
        if (x < 0.0f || y < 0.0f || time > 1.1f || !inside(state, cell) ||
            state->terrain[node_at(state, cell)] != MINE_FLOOR ||
            (state->enemies_stunned && time * 1000.0f > state->stun_remaining_ms)) {
            break;
        }
        for (index = 0; index < state->enemy_count; ++index) {
            const MineMotionSample *enemy = &samples[index];
            float dx = enemy->x + enemy->vx * time - x;
            float dy = enemy->y + enemy->vy * time - y;
            float radius_sq = dx * dx + dy * dy;
            if (length >= 1.0f && radius_sq < 0.09f &&
                (state->enemies_stunned || enemy->vx != 0.0f || enemy->vy != 0.0f)) {
                float score = (0.09f - radius_sq) * 10.0f + 1.1f - time;
                if (score > best) {
                    best = score;
                }
            }
        }
    }
    return best;
}

static int setup_path_clear(const MineState *state, const MineMotionSample *samples,
                            MineCell stand, float turn, float travel, float aim)
{
    uint8_t step;
    for (step = 0; step <= 4; ++step) {
        float fraction = step * 0.25f;
        float x = state->player.x + (stand.x - state->player.x) * fraction;
        float y = state->player.y + (stand.y - state->player.y) * fraction;
        const float max_exposure = 0.66f;
        if (exposure(samples, state->enemy_count, state->player.x, state->player.y, turn * fraction) > max_exposure ||
            exposure(samples, state->enemy_count, x, y, turn + travel * fraction) > max_exposure ||
            exposure(samples, state->enemy_count, stand.x, stand.y, turn + travel + aim * fraction) > max_exposure) {
            return 0;
        }
    }
    return 1;
}

int mine_shovel_setup(const MineState *state, const MinePlan *primary,
                      const MineMotionSample *enemies, MineShovelSetupMode mode, MinePlan *setup)
{
    uint8_t direction, best_direction = MINE_WAIT;
    float best = 0.0f;
    float travel;
    float turn_seconds;
    if (primary == NULL || enemies == NULL || setup == NULL || primary == setup ||
        !valid_state(state) || !state->running || !state->centered || !state->shovel_ready ||
        !state->enemy_count || state->bomb_active || !state->command_horizon_ms ||
        mode < MINE_SHOVEL_ON_ROUTE || mode > MINE_SHOVEL_OFF_ROUTE ||
        primary->action >= 4 || primary->route_length == 0 || primary->route_length > MINE_MAX_CELLS ||
        route_heading(state->player, primary->route[0]) != primary->action ||
        state->time_left_ms <= 2000u + (uint64_t)state->command_horizon_ms * primary->route_length) {
        return 0;
    }
    travel = state->command_horizon_ms / 1000.0f;
    turn_seconds = state->quarter_turn_ms / 1000.0f;
    for (direction = 0; direction < 4; ++direction) {
        MineCell stand = neighbor(state->player, direction);
        float turn = turn_seconds * quarter_turns(state->facing, direction);
        int off_route = direction != primary->action;
        uint8_t heading;
        if ((mode == MINE_SHOVEL_ON_ROUTE && off_route) || (mode == MINE_SHOVEL_OFF_ROUTE && !off_route) ||
            (state->rolling && direction != state->facing) ||
            (!off_route && primary->stop_after <= 1) || !inside(state, stand) ||
            state->terrain[node_at(state, stand)] != MINE_FLOOR || occupied_soon(state, stand) ||
            (primary->route_length == 1 && off_route)) {
            continue;
        }
        for (heading = 0; heading < 4; ++heading) {
            float aim = turn_seconds * quarter_turns(direction, heading);
            float benefit = setup_shot_score(state, enemies, stand, heading, turn + travel + aim);
            if (benefit <= 0.0f) {
                continue;
            }
            benefit -= off_route ? 0.35f : 0.0f;
            if (benefit > best && setup_path_clear(state, enemies, stand, turn, travel, aim)) {
                best = benefit;
                best_direction = direction;
            }
        }
    }
    if (best_direction == MINE_WAIT) {
        return 0;
    }
    memset(setup, 0, sizeof(*setup));
    setup->status = MINE_PLAN_OK;
    setup->action = best_direction;
    setup->route_length = setup->stop_after = 1;
    setup->cost = 1;
    setup->route[0] = neighbor(state->player, best_direction);
    return 1;
}

int mine_target_features(const MineState *state, const MinePlan *route, const MineTargetContext *context,
                         float features[MINE_TARGET_FEATURES])
{
    uint16_t step;
    uint16_t soil = 0, crystals = 0, gold = 0, crates = 0, remaining = 0;
    uint16_t next_crystal = UINT16_MAX;
    uint8_t collected[(MINE_MAX_CELLS + 7) / 8] = {0};
    uint16_t turns = 0;
    uint8_t heading;
    MineCell previous;
    MineCell goal;
    float first_turn = 0.0f;
    float risk = 0.0f;
    float travel = 0.0f;
    float cell_seconds;
    float launch_and_stop;
    if (state == NULL || route == NULL || context == NULL || features == NULL ||
        state->width == 0 || state->width > MINE_MAX_WIDTH || state->height == 0 ||
        state->height > MINE_MAX_HEIGHT || state->facing >= 4 || state->enemy_count > MINE_MAX_ENEMIES ||
        route->route_length == 0 || route->route_length > MINE_MAX_CELLS || context->maximum_speed <= 0.0f) {
        return 0;
    }
    previous = state->player;
    heading = state->facing;
    goal = route->route[route->route_length - 1];
    cell_seconds = 1.0f / context->maximum_speed;
    launch_and_stop = state->command_horizon_ms / 1000.0f - cell_seconds;
    if (launch_and_stop < 0.0f) {
        launch_and_stop = 0.0f;
    }
    for (step = 0; step < route->route_length; ++step) {
        MineCell cell = route->route[step];
        uint8_t direction = route_heading(previous, cell);
        uint16_t node;
        float rotation;
        if (direction >= 4 || !inside(state, cell)) {
            return 0;
        }
        node = node_at(state, cell);
        soil += state->terrain[node] == MINE_SOIL;
        crystals += state->gems[node];
        if (state->gems[node]) {
            collected[node / 8] |= (uint8_t)(1u << (node % 8));
        }
        gold += context->gold != NULL && context->gold[node];
        crates += context->crates != NULL && context->crates[node];
        rotation = quarter_turns(heading, direction) * (state->quarter_turn_ms / 1000.0f);
        if (step == 0) {
            float rolling_fraction = context->speed / context->maximum_speed;
            if (rolling_fraction > 1.0f) {
                rolling_fraction = 1.0f;
            }
            first_turn = rotation;
            travel += launch_and_stop;
            if (state->rolling && heading == direction && rolling_fraction > 0.0f) {
                travel -= 0.5f * rolling_fraction * launch_and_stop;
            }
        } else if (direction != heading) {
            ++turns;
            travel += launch_and_stop;
        }
        travel += rotation + cell_seconds;
        if (step < 3 && context->enemies != NULL) {
            float current = exposure(context->enemies, state->enemy_count, cell.x, cell.y, travel);
            if (current > risk) {
                risk = current;
            }
        }
        heading = direction;
        previous = cell;
    }
    for (step = 0; step < state->width * state->height; ++step) {
        if (state->gems[step]) {
            MineCell cell = cell_at(state, step);
            uint16_t distance = gap(goal, cell);
            ++remaining;
            if (!(collected[step / 8] & (1u << (step % 8))) && distance < next_crystal) {
                next_crystal = distance;
            }
        }
    }
    features[0] = state->gems[node_at(state, goal)];
    features[1] = route->route_length / 32.0f;
    features[2] = soil / 32.0f;
    features[3] = ((float)route->cost - route->route_length - soil) / 100.0f;
    features[4] = crystals / 8.0f;
    features[5] = gold / 8.0f;
    features[6] = remaining / 12.0f;
    features[7] = context->seconds_left / 60.0f;
    features[8] = context->health / 3.0f;
    features[9] = state->shield_count / 3.0f;
    features[10] = state->protected_now != 0;
    features[11] = travel / 10.0f;
    features[12] = first_turn;
    features[13] = turns / 8.0f;
    features[14] = crates / 4.0f;
    features[15] = context->has_shovel != 0;
    features[16] = route->action == MINE_SHOVEL;
    features[17] = next_crystal == UINT16_MAX ? 0.0f : next_crystal / 16.0f;
    features[18] = risk;
    features[19] = state->bomb_count / 3.0f;
    return 1;
}

static int valid_target_model(const MineTargetModel *model)
{
    return model != NULL && model->weights != NULL && model->inputs > 0 &&
        model->inputs <= MINE_TARGET_FEATURES && model->hidden1 > 0 && model->hidden2 > 0 &&
        model->hidden1 <= MINE_TARGET_MAX_HIDDEN && model->hidden2 <= MINE_TARGET_MAX_HIDDEN;
}

int mine_supply_features(const MineState *state, const MinePlan *mineral, const MinePlan *supply,
                         const MineTargetContext *context, uint8_t recognized_tool,
                         float features[MINE_SUPPLY_FEATURES])
{
    float direct[MINE_TARGET_FEATURES];
    float detour[MINE_TARGET_FEATURES];
    MineCell crate;
    MineCell destination;
    if (features == NULL || !mine_target_features(state, mineral, context, direct) ||
        !mine_target_features(state, supply, context, detour)) {
        return 0;
    }
    crate = supply->route[supply->route_length - 1];
    destination = mineral->route[mineral->route_length - 1];
    features[0] = detour[11];
    features[1] = detour[11] + gap(crate, destination) / (10.0f * context->maximum_speed) - direct[11];
    features[2] = detour[18];
    features[3] = detour[12];
    features[4] = detour[8];
    features[5] = detour[9];
    features[6] = detour[15];
    features[7] = detour[19];
    features[8] = detour[7];
    features[9] = state->enemy_count / 12.0f;
    features[10] = recognized_tool == MINE_SHOVEL;
    features[11] = recognized_tool == MINE_SHIELD;
    features[12] = recognized_tool == MINE_BOMB;
    features[13] = recognized_tool == MINE_DRILL;
    features[14] = recognized_tool == MINE_BEACON;
    return 1;
}

static float dense_unit(const float *weights, const float *inputs, uint16_t count)
{
    float value = 0.0f;
    uint16_t index;
    for (index = 0; index < count; ++index) {
        value += weights[index] * inputs[index];
    }
    return value + weights[count];
}

float mine_target_score(const MineTargetModel *model, const float *features)
{
    float first[MINE_TARGET_MAX_HIDDEN];
    float second[MINE_TARGET_MAX_HIDDEN];
    const float *weights;
    uint16_t index;
    if (!valid_target_model(model) || features == NULL) {
        return 0.0f;
    }
    weights = model->weights;
    for (index = 0; index < model->hidden1; ++index) {
        float value = dense_unit(weights, features, model->inputs);
        first[index] = value > 0.0f ? value : 0.0f;
        weights += model->inputs + 1u;
    }
    for (index = 0; index < model->hidden2; ++index) {
        float value = dense_unit(weights, first, model->hidden1);
        second[index] = value > 0.0f ? value : 0.0f;
        weights += model->hidden1 + 1u;
    }
    return dense_unit(weights, second, model->hidden2);
}

int mine_target_best(const MineTargetModel *model, const float *features, uint16_t count)
{
    float best_score;
    uint16_t best = 0;
    uint16_t index;
    if (!valid_target_model(model) || features == NULL || count == 0) {
        return -1;
    }
    best_score = mine_target_score(model, features);
    for (index = 1; index < count; ++index) {
        float score = mine_target_score(model, features + (size_t)index * model->inputs);
        if (score > best_score) {
            best = index;
            best_score = score;
        }
    }
    return best;
}

int mine_shovel_should_throw(const MineTargetModel *model, const float features[MINE_SHOVEL_FEATURES], float margin)
{
    return !valid_target_model(model) || model->inputs != MINE_SHOVEL_FEATURES || features == NULL ||
        mine_target_score(model, features) >= -margin;
}

int mine_supply_best(const MineTargetModel *model, const float *features, uint16_t count, float minimum_gain)
{
    int best;
    if (model == NULL || model->inputs != MINE_SUPPLY_FEATURES) {
        return -1;
    }
    best = mine_target_best(model, features, count);
    return best >= 0 && mine_target_score(model, features + (size_t)best * model->inputs) > minimum_gain ? best : -1;
}

static void transit_features(const MineState *state, const MineMotionSample *samples, const MinePlan *route,
                             uint16_t primary_length, uint8_t kind, float speed, uint8_t health,
                             uint8_t waits, MineTransitFeatures *result)
{
    MineCell start = state->player;
    MineCell first = route->route[0];
    uint8_t heading = route_heading(start, first);
    float turn = quarter_turns(state->facing, heading) * (state->quarter_turn_ms / 1000.0f);
    float delay = turn + (kind == MINE_TRANSIT_YIELD ? 0.1f : 0.0f);
    float movement = state->command_horizon_ms / 1000.0f;
    float *value = result->value;
    uint8_t step;
    value[kind] = 1.0f;
    for (step = 0; step <= 8; ++step) {
        float fraction = step / 8.0f;
        float stationary = exposure(samples, state->enemy_count, start.x, start.y, delay * fraction);
        float first_leg = exposure(samples, state->enemy_count, start.x + (first.x - start.x) * fraction,
                                  start.y + (first.y - start.y) * fraction, delay + movement * fraction);
        if (stationary > value[5]) {
            value[5] = stationary;
        }
        if (first_leg > value[3]) {
            value[3] = first_leg;
        }
    }
    if (route->route_length > 1) {
        MineCell next = route->route[1];
        float next_turn = quarter_turns(heading, route_heading(first, next)) * (state->quarter_turn_ms / 1000.0f);
        for (step = 0; step <= 4; ++step) {
            float fraction = step / 4.0f;
            float later = exposure(samples, state->enemy_count, first.x + (next.x - first.x) * fraction,
                                   first.y + (next.y - first.y) * fraction,
                                   delay + movement + next_turn + movement * fraction);
            if (later > value[4]) {
                value[4] = later;
            }
        }
    }
    value[6] = ((int)route->route_length - primary_length) / 8.0f;
    value[7] = turn;
    value[8] = speed / 3.0f;
    value[9] = health / 3.0f;
    value[10] = state->time_left_ms / 60000.0f;
    value[11] = route->route_length / 32.0f;
    value[12] = state->shovel_ready != 0;
    value[13] = waits / 2.0f;
}

uint8_t mine_transit_options(const MineState *state, MinePlanner *planner, const MinePlan *primary,
                             const MineMotionSample *samples, float speed, uint8_t health, uint8_t waits,
                             MinePlan *detour, MineTransitFeatures features[MINE_TRANSIT_OPTIONS])
{
    MineCell next;
    MineCell goal;
    uint8_t available = 1u << MINE_TRANSIT_ADVANCE;
    uint32_t cost;
    if (planner == NULL || primary == NULL || samples == NULL || detour == NULL ||
        features == NULL || detour == primary || !valid_state(state) ||
        !state->running || !state->centered || state->rolling || state->protected_now ||
        state->bomb_active || state->enemies_stunned || state->enemy_count == 0 ||
        (primary->action >= 4 && primary->action != MINE_YIELD) ||
        primary->route_length == 0 || primary->route_length > MINE_MAX_CELLS) {
        return 0;
    }
    next = primary->route[0];
    goal = primary->route[primary->route_length - 1];
    if (!inside(state, next) || !inside(state, goal) || gap(state->player, next) != 1 ||
        state->terrain[node_at(state, next)] == MINE_ROCK ||
        state->terrain[node_at(state, goal)] == MINE_ROCK ||
        (primary->route_length > 1 &&
         (!inside(state, primary->route[1]) || gap(next, primary->route[1]) != 1))) {
        return 0;
    }
    memset(features, 0, sizeof(*features) * MINE_TRANSIT_OPTIONS);
    transit_features(state, samples, primary, primary->route_length, MINE_TRANSIT_ADVANCE,
                     speed, health, waits, &features[MINE_TRANSIT_ADVANCE]);
    if (features[MINE_TRANSIT_ADVANCE].value[3] < 0.15f &&
        features[MINE_TRANSIT_ADVANCE].value[4] < 0.25f &&
        features[MINE_TRANSIT_ADVANCE].value[5] < 0.15f) {
        return 0;
    }
    if (waits < 2) {
        transit_features(state, samples, primary, primary->route_length, MINE_TRANSIT_YIELD,
                         speed, health, waits, &features[MINE_TRANSIT_YIELD]);
        if (features[MINE_TRANSIT_YIELD].value[5] < 0.9f) {
            available |= 1u << MINE_TRANSIT_YIELD;
        }
    }
    if (gap(next, goal) != 0 && gap(state->player, goal) != 0) {
        build_costs(state, planner);
        cost = search(state, planner, node_at(state, goal), node_at(state, next));
        if (cost < MINE_INFINITY) {
            save_route(state, planner, node_at(state, goal), detour);
            if (detour->route_length <= primary->route_length + 6u) {
                detour->action = route_heading(state->player, detour->route[0]);
                detour->status = MINE_PLAN_OK;
                detour->cost = cost;
                detour->stop_after = 1;
                transit_features(state, samples, detour, primary->route_length, MINE_TRANSIT_DETOUR,
                                 speed, health, waits, &features[MINE_TRANSIT_DETOUR]);
                available |= 1u << MINE_TRANSIT_DETOUR;
            }
        }
    }
    return available == (1u << MINE_TRANSIT_ADVANCE) ? 0 : available;
}

float mine_transit_score(const MineTransitFeatures *features, const float weights[MINE_TRANSIT_WEIGHTS])
{
    const float *output = weights + MINE_TRANSIT_HIDDEN * (MINE_TRANSIT_FEATURES + 1);
    float score = output[MINE_TRANSIT_HIDDEN];
    uint8_t unit;
    for (unit = 0; unit < MINE_TRANSIT_HIDDEN; ++unit) {
        const float *row = weights + unit * (MINE_TRANSIT_FEATURES + 1);
        float activation = row[MINE_TRANSIT_FEATURES];
        uint8_t index;
        for (index = 0; index < MINE_TRANSIT_FEATURES; ++index) {
            activation += row[index] * features->value[index];
        }
        if (activation > 0.0f) {
            score += output[unit] * activation;
        }
    }
    return score;
}

MineTransitKind mine_transit_select(const MineTransitFeatures features[MINE_TRANSIT_OPTIONS],
                                    uint8_t available, MineTransitKind baseline,
                                    const float weights[MINE_TRANSIT_WEIGHTS], float margin)
{
    MineTransitKind best_kind = MINE_TRANSIT_BASELINE;
    float best_score;
    uint8_t kind;
    if (features == NULL || weights == NULL || (unsigned int)baseline >= MINE_TRANSIT_OPTIONS ||
        !(available & (1u << baseline))) {
        return MINE_TRANSIT_BASELINE;
    }
    best_score = mine_transit_score(&features[baseline], weights) + margin;
    for (kind = 0; kind < MINE_TRANSIT_OPTIONS; ++kind) {
        if (kind != baseline && (available & (1u << kind))) {
            float score = mine_transit_score(&features[kind], weights);
            if (score > best_score) {
                best_score = score;
                best_kind = (MineTransitKind)kind;
            }
        }
    }
    return best_kind;
}
