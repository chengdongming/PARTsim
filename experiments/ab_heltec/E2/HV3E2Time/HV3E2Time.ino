// Heltec WiFi LoRa 32 V3. Keep TimingBench.h in this sketch folder.
// Serial 115200: T measures once, L repeats the same RAM log until reset.
#include "TimingBench.h"
void setup() { bench.begin(); }
void loop() { bench.poll(); }
