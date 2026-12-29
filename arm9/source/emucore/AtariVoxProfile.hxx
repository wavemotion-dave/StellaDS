#ifndef ATARIVOX_PROFILE_HXX
#define ATARIVOX_PROFILE_HXX

#include <stdint.h>

namespace AtariVoxProfile
{
  enum Category { Other, Emulation, Speech, Plumbing, Count };

  struct Percentages
  {
    unsigned emulation, speech, plumbing;
  };

  class Counters
  {
    public:
      Counters() : myLast(0), myCategory(Other), myTotal(0)
      {
        for (unsigned i = 0; i < Count; ++i) myTicks[i] = 0;
      }

      Category select(Category category, uint16_t now)
      {
        const uint16_t elapsed = now - myLast;
        myTicks[myCategory] += elapsed;
        myTotal += elapsed;
        myLast = now;
        const Category previous = myCategory;
        myCategory = category;
        return previous;
      }

      Percentages snapshot(uint16_t now)
      {
        return finishWindow(now).percentages();
      }

      Counters finishWindow(uint16_t now)
      {
        select(myCategory, now);
        const Counters window = *this;
        for (unsigned i = 0; i < Count; ++i) myTicks[i] = 0;
        myTotal = 0;
        return window;
      }

      Percentages percentages() const
      {
        Percentages result = {0, 0, 0};
        if (myTotal)
        {
          result.emulation = static_cast<uint64_t>(myTicks[Emulation]) * 100 / myTotal;
          result.speech = static_cast<uint64_t>(myTicks[Speech]) * 100 / myTotal;
          result.plumbing = static_cast<uint64_t>(myTicks[Plumbing]) * 100 / myTotal;
        }
        return result;
      }

    private:
      uint16_t myLast;
      Category myCategory;
      uint32_t myTicks[Count], myTotal;
  };

#if ATARIVOX_PROFILE
  void start();
  void stop();
  Percentages snapshot();
  Category enter(Category category);
  void leave(Category category);

  class Scope
  {
    public:
      explicit Scope(Category category) : myPrevious(enter(category)) {}
      ~Scope() { leave(myPrevious); }
    private:
      Category myPrevious;
      Scope(const Scope&);
      Scope& operator=(const Scope&);
  };
#endif
}

#if ATARIVOX_PROFILE
#define AVOX_PROFILE_SCOPE(category) \
  AtariVoxProfile::Scope avoxProfileScope(AtariVoxProfile::category)
#else
#define AVOX_PROFILE_SCOPE(category) ((void)0)
#endif

#endif
