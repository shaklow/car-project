#ifndef MINE_BENCH_H
#define MINE_BENCH_H

/* Set to 0 in the firmware build to disable the startup benchmark. */
#ifndef MINE_MODEL_BENCH
#define MINE_MODEL_BENCH 1
#endif

int mine_bench_run(void);

#endif
