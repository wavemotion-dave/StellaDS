#ifndef ATARIVOX_SERIAL_HXX
#define ATARIVOX_SERIAL_HXX

#include <stdint.h>

class AtariVoxSerial
{
  public:
    explicit AtariVoxSerial(uint32_t cpuRate, bool line = true)
      : myCpuRate(cpuRate), myStart(0), myNext(0), myBit(0),
        myByte(0), myLine(line), myReceiving(false) {}

    // Sample all bit centres up to now using the line level before this write.
    bool advance(uint32_t now, uint32_t& byteCycle, uint8_t& byte)
    {
      while (myReceiving && static_cast<int32_t>(now - myNext) >= 0)
      {
        if (myBit < 8)
        {
          if (myLine) myByte |= 1u << myBit;
          ++myBit;
          schedule();
        }
        else
        {
          myReceiving = false;
          if (myLine)
          {
            byteCycle = myNext;
            byte = myByte;
            return true;
          }
        }
      }
      return false;
    }

    void write(uint32_t now, bool value)
    {
      if (!myReceiving && myLine && !value)
      {
        myStart = now;
        myBit = 0;
        myByte = 0;
        myReceiving = true;
        schedule();
      }
      myLine = value;
    }

  private:
    void schedule()
    {
      // 1.5 through 9.5 bit periods, rounded up to CPU cycles.
      myNext = myStart + (static_cast<uint64_t>(myCpuRate) *
                          (3 + 2 * myBit) + 38399) / 38400;
    }

    uint32_t myCpuRate, myStart, myNext;
    uint8_t myBit, myByte;
    bool myLine, myReceiving;
};

#endif
