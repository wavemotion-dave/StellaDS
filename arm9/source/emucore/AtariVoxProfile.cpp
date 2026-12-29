#include "AtariVoxProfile.hxx"

#if ATARIVOX_PROFILE
#include <nds.h>

namespace AtariVoxProfile
{
  static Counters counters;
  static bool active = false;

  void start()
  {
    const int ime = enterCriticalSection();
    counters = Counters();
    TIMER3_CR = 0;
    TIMER3_DATA = 0;
    // About 30 us resolution, wrapping every two seconds. No timer interrupt.
    TIMER3_CR = TIMER_ENABLE | TIMER_DIV_1024;
    active = true;
    leaveCriticalSection(ime);
  }

  void stop()
  {
    const int ime = enterCriticalSection();
    active = false;
    TIMER3_CR = 0;
    leaveCriticalSection(ime);
  }

  Category enter(Category category)
  {
    if (!active) return Other;
    const int ime = enterCriticalSection();
    const Category previous = active ? counters.select(category, TIMER3_DATA) : Other;
    leaveCriticalSection(ime);
    return previous;
  }

  void leave(Category category)
  {
    if (!active) return;
    const int ime = enterCriticalSection();
    if (active) counters.select(category, TIMER3_DATA);
    leaveCriticalSection(ime);
  }

  Percentages snapshot()
  {
    const int ime = enterCriticalSection();
    const Counters window = active ? counters.finishWindow(TIMER3_DATA) : Counters();
    leaveCriticalSection(ime);
    return window.percentages();
  }
}
#endif
