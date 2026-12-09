#ifndef BENCH_H
#define BENCH_H

// Bench/diagnostics entry points. Only compiled into the [env:bench] build
// (-D BENCH_MODE). The production image has no reference to this file.

#ifdef BENCH_MODE

void benchSetup();
void benchLoop();

#endif // BENCH_MODE

#endif // BENCH_H
