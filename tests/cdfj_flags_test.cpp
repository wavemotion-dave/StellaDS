#include <cassert>
#include <cstdint>
#include <cstdio>

namespace {
using u8 = uint8_t;
u8 code[16], ram[256];
u8* myDPCptr = code;
u8* fast_cart_buffer = code;
u8 myDataStreamFetch, fetchedValue, A, N, notZ;
unsigned cdfjFetcherOffset, gSystemCycles, PC, fetches;
const unsigned f8_bankbit = sizeof code - 1;

u8 peek_DataStreamPlus(unsigned)
{
  ++fetches;
  return fetchedValue;
}

u8 peek_DataStreamPlusPlus(unsigned address)
{
  return peek_DataStreamPlus(address);
}

void poke_small(u8 address, u8 value)
{
  ram[address] = value;
}

void folded()
{
#define DATA_STREAMS_PLUS
  switch (0xa9) {
#include "cdfj_lda.inc"
  }
#undef DATA_STREAMS_PLUS
}

void rewritten()
{
  switch (0x62) {
#include "cdfj_fast_sta.inc"
  }
}

void check(bool enhanced, u8 immediate, u8 oldFlags, bool fetch = false)
{
  PC = gSystemCycles = fetches = 0;
  code[0] = immediate;
  code[1] = 0x85;
  code[2] = 0x8e;
  myDataStreamFetch = fetch ? 1 : 0;
  cdfjFetcherOffset = fetch ? immediate : 0;
  fetchedValue = fetch ? 0 : immediate;
  N = notZ = oldFlags;
  if (enhanced) rewritten();
  else folded();
  assert(A == fetchedValue && ram[0x8e] == fetchedValue);
  assert(N == fetchedValue && notZ == fetchedValue);
  assert(PC == 3 && gSystemCycles == 4);
  assert(fetches == (fetch ? 1u : 0u));
}
}

int main()
{
  const bool variants[] = {false, true};
  for (bool enhanced : variants)
  {
    check(enhanced, 0xe9, 0);
    check(enhanced, 0, 0x80);
    check(enhanced, 0x7f, 0x80);
    check(enhanced, 0xe9, 0x80, true);
  }
  puts("CDFJ+/CDFJ++ LDA/STA: flags, data fetch, writes, PC and cycles OK");
}
