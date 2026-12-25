#include "mine_bench.h"

#include <stdio.h>

#include "mine_bench_fixture.h"
#include "shield_weights.h"
#include "small_weights.h"
#include "supply_weights.h"
#include "transit_weights.h"
#include "wide_weights.h"

#ifndef MINE_BENCH_HOST
#include "fsl_device_registers.h"
#endif

static MinePlanner workspace;
static MinePlan route;
static float mineral_features[BENCH_TARGETS * MINE_TARGET_FEATURES];

static int prepare_minerals(void)
{
    uint16_t index;
    if (mine_planner_prepare_routes(&fixture_state, &workspace) != MINE_PLAN_OK) {
        return 0;
    }
    for (index = 0; index < BENCH_TARGETS; ++index) {
        if (mine_planner_prepared_to(&fixture_state, &workspace, fixture_targets[index], &route) != MINE_PLAN_OK ||
            !mine_target_features(&fixture_state, &route, &fixture_context, mineral_features + index * MINE_TARGET_FEATURES)) {
            return 0;
        }
    }
    return 1;
}

static int score_small(void)
{
    return mine_target_best(&mine_small_model, mineral_features, BENCH_TARGETS);
}

static int score_wide(void)
{
    return mine_target_best(&mine_wide_model, mineral_features, BENCH_TARGETS);
}

static int score_transit(void)
{
    return mine_transit_select(fixture_transit, 7, MINE_TRANSIT_ADVANCE, mine_transit_weights, MINE_TRANSIT_MARGIN);
}

static int score_supply(void)
{
    return mine_supply_best(&mine_supply_model, fixture_supply, BENCH_SUPPLIES, mine_supply_margin);
}

static int score_shield(void)
{
    return mine_target_score(&mine_shield_model, fixture_shield) > mine_shield_margin;
}

static int score_combined(void)
{
    int mineral = score_wide();
    int transit = score_transit();
    int supply = score_supply();
    return mineral * 32 + transit * 8 + supply + 1;
}

static int decide_small(void)
{
    return prepare_minerals() ? score_small() : -1;
}

static int decide_wide(void)
{
    return prepare_minerals() ? score_wide() : -1;
}

static int measure_empty(void)
{
    return 0;
}

typedef struct {
    const char *name;
    int (*run)(void);
    int expected;
} BenchCase;

static const BenchCase cases[] = {
    {"empty", measure_empty, 0},
    {"small_score_13", score_small, EXPECT_SMALL},
    {"wide_score_13", score_wide, EXPECT_WIDE},
    {"transit_score_3", score_transit, EXPECT_TRANSIT},
    {"supply_score_5", score_supply, EXPECT_SUPPLY},
    {"shield_score_1", score_shield, EXPECT_SHIELD},
    {"wide_transit_supply_score", score_combined, EXPECT_WIDE * 32 + EXPECT_TRANSIT * 8 + EXPECT_SUPPLY + 1},
    {"small_mineral_decision", decide_small, EXPECT_SMALL},
    {"wide_mineral_decision", decide_wide, EXPECT_WIDE},
};

#ifndef MINE_BENCH_HOST

#define BENCH_SAMPLES 100u
#define BENCH_WARMUP 8u
#define DWT_LOCK_ACCESS (*(volatile uint32_t *)(DWT_BASE + 0xFB0u))
#define DWT_LOCK_STATUS (*(volatile const uint32_t *)(DWT_BASE + 0xFB4u))
#define DWT_LOCK_PRESENT 1u
#define DWT_UNLOCK_KEY 0xC5ACCE55u

static uint32_t samples[BENCH_SAMPLES];
static volatile int result_sink;

static int start_cycle_counter(void)
{
    uint32_t start;
    unsigned probe;
    CoreDebug->DEMCR |= CoreDebug_DEMCR_TRCENA_Msk;
    __DSB();
    __ISB();
    if ((DWT->CTRL & DWT_CTRL_NOCYCCNT_Msk) != 0u) {
        return 0;
    }
    if ((DWT_LOCK_STATUS & DWT_LOCK_PRESENT) != 0u) {
        DWT_LOCK_ACCESS = DWT_UNLOCK_KEY;
    }
    DWT->CTRL |= DWT_CTRL_CYCCNTENA_Msk;
    __DSB();
    __ISB();
    start = DWT->CYCCNT;
    for (probe = 0; probe < 32u; ++probe) {
        __NOP();
    }
    return DWT->CYCCNT != start;
}

static unsigned long cycles_to_ns(uint32_t cycles)
{
    return (unsigned long)((uint64_t)cycles * 1000000000u / SystemCoreClock);
}

static int run_timed_case(const BenchCase *test)
{
    uint64_t sum = 0;
    unsigned index;
    unsigned long mean_ns, max_ns;
    uint32_t average;
    for (index = 0; index < BENCH_WARMUP; ++index) {
        result_sink = test->run();
    }
    for (index = 0; index < BENCH_SAMPLES; ++index) {
        uint32_t start;
        int result;
        __DSB();
        __ISB();
        start = DWT->CYCCNT;
        result = test->run();
        __DSB();
        __ISB();
        samples[index] = DWT->CYCCNT - start;
        result_sink = result;
        if (result != test->expected || samples[index] == 0u) {
            printf("FAIL %s result=%d expected=%d cycles=%lu\r\n",
                   test->name, result, test->expected, (unsigned long)samples[index]);
            return 0;
        }
        sum += samples[index];
    }
    for (index = 1; index < BENCH_SAMPLES; ++index) {
        uint32_t value = samples[index];
        unsigned position = index;
        while (position > 0u && samples[position - 1u] > value) {
            samples[position] = samples[position - 1u];
            --position;
        }
        samples[position] = value;
    }
    average = (uint32_t)(sum / BENCH_SAMPLES);
    mean_ns = cycles_to_ns(average);
    max_ns = cycles_to_ns(samples[BENCH_SAMPLES - 1u]);
    printf("%s,%lu,%lu,%lu,%lu,%lu.%03lu,%lu.%03lu\r\n",
           test->name, (unsigned long)samples[0], (unsigned long)average,
           (unsigned long)samples[(95u * BENCH_SAMPLES + 99u) / 100u - 1u],
           (unsigned long)samples[BENCH_SAMPLES - 1u],
           mean_ns / 1000u, mean_ns % 1000u, max_ns / 1000u, max_ns % 1000u);
    return 1;
}

#endif

int mine_bench_run(void)
{
    unsigned index;
    printf("\r\nRT1064 mine model benchmark\r\n");
    if (!prepare_minerals()) {
        printf("FAIL mineral fixture\r\n");
        return 0;
    }
#ifndef MINE_BENCH_HOST
    if (SystemCoreClock == 0u || !start_cycle_counter()) {
        printf("FAIL DWT cycle counter unavailable\r\n");
        return 0;
    }
    printf("clock_hz=%lu samples=%u warmup=%u\r\n",
           (unsigned long)SystemCoreClock, BENCH_SAMPLES, BENCH_WARMUP);
    printf("cache_control=0x%08lx\r\n", (unsigned long)SCB->CCR);
    printf("weights_bytes small=%lu wide=%lu transit=%lu supply=%lu shield=%lu\r\n",
           (unsigned long)sizeof(mine_small_weights), (unsigned long)sizeof(mine_wide_weights),
           (unsigned long)sizeof(mine_transit_weights), (unsigned long)sizeof(mine_supply_weights),
           (unsigned long)sizeof(mine_shield_weights));
    printf("scratch_bytes=%lu\r\n",
           (unsigned long)(sizeof(workspace) + sizeof(route) + sizeof(mineral_features) + sizeof(samples)));
    printf("case,min_cycles,mean_cycles,p95_cycles,max_cycles,mean_us,max_us\r\n");
#endif
    for (index = 0; index < sizeof(cases) / sizeof(cases[0]); ++index) {
#ifdef MINE_BENCH_HOST
        int result = cases[index].run();
        if (result != cases[index].expected) {
            printf("FAIL %s result=%d expected=%d\n", cases[index].name, result, cases[index].expected);
            return 0;
        }
        printf("PASS %s result=%d\n", cases[index].name, result);
#else
        if (!run_timed_case(&cases[index])) {
            return 0;
        }
#endif
    }
    printf("PASS benchmark fixture\r\n");
    return 1;
}

#ifdef MINE_BENCH_HOST
int main(void)
{
    return !mine_bench_run();
}
#endif
