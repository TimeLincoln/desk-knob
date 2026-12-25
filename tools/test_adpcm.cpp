// c++ -O1 -o /tmp/t tools/test_adpcm.cpp && /tmp/t < packed > sound   Unpacks pieces of 184 bytes: tools/test_assistant.py compares them
#include <stdio.h>
#include "../src/adpcm.h"
int main() {
  uint8_t in[184];
  int16_t out[360];
  while (fread(in, 1, sizeof in, stdin) == sizeof in) {
    if (adpcmUnpack(in, sizeof in, out, 360) != 360) return 1;
    fwrite(out, 2, 360, stdout);
  }
  return adpcmUnpack(in, 3, out, 360) || adpcmUnpack(in, 184, out, 10) > 10;
}
