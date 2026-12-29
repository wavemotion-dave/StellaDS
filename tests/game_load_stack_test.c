#include <assert.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

extern bool dsLoadGameWithStack(char* filename, void* stackTop);

static uint8_t* stackBase;
static uintptr_t expectedOldStack;
static bool expectedResult;
static unsigned calls;
enum { StackSize = 32768 };

static inline uintptr_t currentStack(void)
{
  uintptr_t result;
  __asm__ volatile("mov %0, sp" : "=r"(result));
  return result;
}

static __attribute__((noinline)) unsigned nested(unsigned input)
{
  volatile uint8_t scratch[512];
  assert(!(currentStack() & 7));
  for (unsigned i = 0; i < sizeof scratch; ++i) scratch[i] = (uint8_t)(input + i);
  return scratch[0] + scratch[sizeof scratch - 1];
}

bool dsLoadGameOnMainStack(char* filename, uintptr_t oldStack)
{
  volatile uint8_t scratch[8192];
  const uintptr_t sp = currentStack();
  assert(!strcmp(filename, "game.bin"));
  assert(oldStack == expectedOldStack);
  assert(sp >= (uintptr_t)stackBase + 256 && sp < (uintptr_t)stackBase + StackSize);
  assert(!(sp & 7));
  assert((uintptr_t)scratch >= (uintptr_t)stackBase);
  assert((uintptr_t)(scratch + sizeof scratch) <= (uintptr_t)stackBase + StackSize);
  for (unsigned i = 0; i < sizeof scratch; ++i) scratch[i] = (uint8_t)i;
  assert(nested(scratch[4095]) == 509);
  assert(scratch[0] == 0 && scratch[8191] == 255);
  ++calls;
  return expectedResult;
}

int main(void)
{
  stackBase = malloc(StackSize);
  assert(stackBase && !((uintptr_t)stackBase & 7));
  memset(stackBase, 0xA5, StackSize);
  for (unsigned i = 0; i < 2; ++i)
  {
    expectedResult = i != 0;
    const uintptr_t original = currentStack();
    expectedOldStack = original - 8;
    const bool result = dsLoadGameWithStack("game.bin", stackBase + StackSize);
    assert(result == expectedResult && currentStack() == original);
  }
  unsigned unused = 0;
  while (unused < StackSize && stackBase[unused] == 0xA5) ++unused;
  assert(calls == 2 && unused >= 256 && StackSize - unused >= 8192);
  printf("Game load ARM stack: restored arguments/SP/results, %u bytes used, guard intact\n",
         StackSize - unused);
  free(stackBase);
  return 0;
}
