#include "../arm9/source/emucore/AtariVoxProfile.hxx"
#include <cassert>
#include <cstdio>

using namespace AtariVoxProfile;

int main()
{
  Counters counters;
  assert(counters.select(Emulation, 100) == Other);
  assert(counters.select(Plumbing, 200) == Emulation);
  assert(counters.select(Speech, 250) == Plumbing);
  // An audio interrupt pauses synthesis; its mixer is nested plumbing.
  assert(counters.select(Emulation, 350) == Speech);
  assert(counters.select(Plumbing, 370) == Emulation);
  assert(counters.select(Emulation, 400) == Plumbing);
  assert(counters.select(Speech, 420) == Emulation);
  assert(counters.select(Plumbing, 520) == Speech);
  assert(counters.select(Emulation, 550) == Plumbing);
  assert(counters.select(Other, 650) == Emulation);
  Percentages stats = counters.snapshot(1000);
  assert(stats.emulation == 24);
  assert(stats.speech == 20);
  assert(stats.plumbing == 11);

  // A snapshot clears the window without disturbing an active scope.
  counters.select(Speech, 1100);
  stats = counters.snapshot(1200);
  assert(stats.speech == 50 && stats.emulation == 0 && stats.plumbing == 0);
  stats = counters.snapshot(1300);
  assert(stats.speech == 100);
  stats = counters.snapshot(1300);
  assert(stats.speech == 0);

  Counters wrapping;
  wrapping.select(Other, 65000);
  wrapping.snapshot(65000);
  wrapping.select(Emulation, 65000);
  wrapping.select(Speech, 100);
  wrapping.select(Plumbing, 200);
  wrapping.select(Other, 300);
  stats = wrapping.snapshot(464);
  assert(stats.emulation == 63 && stats.speech == 10 && stats.plumbing == 10);

  Counters repeated;
  repeated.select(Plumbing, 0);
  repeated.select(Plumbing, 100);
  stats = repeated.snapshot(200);
  assert(stats.plumbing == 100);
  puts("AtariVox profiling: exclusive nesting, interrupt attribution, windows and timer wrap OK");
}
