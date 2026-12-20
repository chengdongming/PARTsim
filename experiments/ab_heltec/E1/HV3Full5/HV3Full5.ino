// Heltec WiFi LoRa 32 V3, dual-core Arduino ESP32. A1..A6, 5 rounds.
// Single PRG press. LED counts phase; solid = error, fast = complete.
// Serial 115200. No AB. No WiFi/BT initialization. Software SPI for radio.
#include <Arduino.h>
#include <string.h>
#include <Preferences.h>
#include <esp_freertos_hooks.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#if CONFIG_FREERTOS_UNICORE
#error "Dual-core build required"
#endif
#include <esp32-hal-cpu.h>
#include <driver/gpio.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <esp_attr.h>

#if !defined(CONFIG_IDF_TARGET_ESP32S3)
#error "Select WiFi LoRa 32(V3), ESP32-S3"
#endif
static_assert(LED_BUILTIN == 35 && Vext == 36, "Verify the Heltec WiFi LoRa 32 V3 board definition");
static constexpr uint64_t durationUs = 90000000ULL;
static constexpr uint32_t token = 0x5AF50000u;
RTC_DATA_ATTR static volatile uint32_t pendingSleep = 0;

static void stopInvalid(const char *reason) {
  digitalWrite(LED_BUILTIN, HIGH);
  Serial.printf("A1A_FAIL,%s\n",reason);
  Serial.flush();
  for (;;) delay(1000);
}

static void flashStage(unsigned n) {
  for (unsigned i=0; i<n; ++i) {
    digitalWrite(LED_BUILTIN,HIGH);
    delay(180);
    digitalWrite(LED_BUILTIN,LOW);
    delay(220);
  }
  delay(1000);
}

static void waitButton(int level) {
  do {
    while (digitalRead(0)!=level) delay(10);
    delay(35);
  } while (digitalRead(0)!=level);
}

static constexpr int nssPin=8, clkPin=9, txPin=10, rxPin=11, rstPin=12, busyPin=13;

static void waitReady() {
  for (int i=0;i<100;i++) {
    if (!digitalRead(busyPin)) return;
    delay(1);
  }
  stopInvalid("BUSY_TIMEOUT");
}

static uint8_t exchangeByte(uint8_t value) {
  uint8_t result=0;
  for (int i=7;i>=0;--i) {
    digitalWrite(txPin,(value>>i)&1);
    delayMicroseconds(2);
    digitalWrite(clkPin,HIGH);
    delayMicroseconds(2);
    result=(result<<1)|digitalRead(rxPin);
    digitalWrite(clkPin,LOW);
  }
  return result;
}

static uint8_t command2(uint8_t opcode) {
  waitReady();
  digitalWrite(nssPin,LOW);
  delayMicroseconds(3);
  exchangeByte(opcode);
  uint8_t result=exchangeByte(0);
  delayMicroseconds(2);
  digitalWrite(nssPin,HIGH);
  delay(3);
  return result;
}

static void configureRadio(bool asleep) {
  pinMode(busyPin,INPUT);
  pinMode(rxPin,INPUT);
  pinMode(nssPin,OUTPUT);
  digitalWrite(nssPin,HIGH);
  pinMode(clkPin,OUTPUT);
  pinMode(txPin,OUTPUT);
  digitalWrite(clkPin,LOW);
  digitalWrite(txPin,LOW);
  pinMode(rstPin,OUTPUT_OPEN_DRAIN);
  digitalWrite(rstPin,LOW);
  delay(2);
  digitalWrite(rstPin,HIGH); // release NRESET to the radio's pull-up
  delay(15);
  command2(0x80); // SetStandby RC
  uint8_t status=command2(0xC0);
  Serial.printf("STATUS,0x%02X\n",(unsigned)status);
  unsigned cs=(status>>1)&7;
  if ((status&0x70)!=0x20 || (cs>=3 && cs<=5)) stopInvalid("STANDBY_STATUS");
  if (asleep) command2(0x84); // SetSleep, cold start, no RTC wake
  // NSS must stay high. A status read here would wake the radio.
  for (int i=0;i<10;i++) {
    delay(2);
    if (digitalRead(busyPin)!=(asleep?HIGH:LOW)) stopInvalid("BUSY_BEFORE");
  }
}

static_assert(configTICK_RATE_HZ==1000, "Use Arduino ESP32 1 kHz tick");
static constexpr unsigned rounds=5;
static constexpr int64_t marginUs=15000000LL;
struct CoreStats {
  uint32_t samples,run,idle,batches,check,paired,joint;
};
RTC_DATA_ATTR static CoreStats results[5][4][2];
static TaskHandle_t workers[2],idleHandles[2];
static volatile uint32_t ticksSeen[2],runTicks[2],idleTicks[2];
static volatile uint32_t pendingMask=0,readyMask=0;
static volatile bool sampling=false;
// 2 ms bins spanning the central minute, one writer per core.
// Each bit signals at least one sample in a bin, not continuous execution.
static DRAM_ATTR uint32_t covered[2][938],activeBins[2][938];
static int64_t startAt;
static uint32_t blocks[2],hashes[2];
static bool wrongCore[2];

// CPU-local tick samples. These are occupancy estimates, not a cycle trace.
static void IRAM_ATTR sampleTask() {
  if(!sampling) return;
  const int c=xPortGetCoreID();
  TaskHandle_t h=xTaskGetCurrentTaskHandle();
  uint32_t elapsed=(uint32_t)(esp_timer_get_time()-startAt-marginUs);
  if(elapsed>=60000000u) return;
  unsigned bin=elapsed/2000u;
  unsigned bitMask=1u<<(bin%32);
  covered[c][bin/32]|=bitMask;
  if(h==workers[c])activeBins[c][bin/32]|=bitMask;
  ++ticksSeen[c];
  if(h==workers[c]) ++runTicks[c];
  if(h==idleHandles[c]) ++idleTicks[c];
}

// Unsigned wraparound is intentional. Verify the whole sequence by composing
// affine transforms in O(log n) instead of repeating the timed workload.
static uint32_t expectedHash(uint32_t seed,uint64_t n) {
  uint32_t a=1664525u,b=1013904223u;
  while(n) {
    if(n&1) seed=seed*a+b;
    b=b*(a+1u); a*=a; n>>=1;
  }
  return seed;
}
static void burn(void* arg) {
  const unsigned c=(uintptr_t)arg;
  idleHandles[c]=xTaskGetIdleTaskHandle();
  __atomic_fetch_or(&readyMask,1u<<c,__ATOMIC_RELEASE);
  for(;;) {
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    const int64_t t0=startAt;
    uint32_t n=0,v=12345u+c;
    bool wrong=false;
    while(esp_timer_get_time()<t0) vTaskDelay(1);
    int64_t nextYield=t0+500000;
    for(;;) {
      int64_t now=esp_timer_get_time();
      if(now>=t0+(int64_t)durationUs) break;
      if(now>=nextYield) {
        // Give both IDLE tasks time to service the task watchdog.
        vTaskDelay(2); nextYield+=500000; continue;
      }
      wrong |= (unsigned)xPortGetCoreID()!=c;
      for(int j=0;j<6000;j++) {
        v=v*1664525u+1013904223u;
        asm volatile("" : "+r"(v));
      }
      n++;
    }
    blocks[c]=n; hashes[c]=v; wrongCore[c]=wrong;
    __atomic_fetch_and(&pendingMask,~(1u<<c),__ATOMIC_RELEASE);
  }
}
static void untilTime(int64_t target) {
  for (;;) {
    int64_t left=target-esp_timer_get_time();
    if(left<=0) return;
    vTaskDelay(left>20000?10:1);
  }
}
static void checkRadio() {
  if(!digitalRead(busyPin)) stopInvalid("RADIO_BUSY_LOW");
}
static void awakeTest(unsigned r,unsigned stage) {
  const unsigned mask=stage-1;
  flashStage(stage);
  checkRadio();
  if(ESP.getCpuFreqMHz()!=240) stopInvalid("FREQ");
  Serial.printf("BEGIN,R%u,A%u,90s\n",r,stage); Serial.flush();
  memset(covered,0,sizeof(covered));
  memset(activeBins,0,sizeof(activeBins));
  startAt=esp_timer_get_time()+20000;
  __atomic_store_n(&pendingMask,mask,__ATOMIC_RELEASE);
  for(unsigned c=0;c<2;c++) {
    ticksSeen[c]=runTicks[c]=idleTicks[c]=0;
    if(mask&(1u<<c)) xTaskNotifyGive(workers[c]);
  }
  untilTime(startAt+marginUs);
  sampling=true;
  untilTime(startAt+(int64_t)durationUs-marginUs);
  sampling=false;
  untilTime(startAt+durationUs);
  while(__atomic_load_n(&pendingMask,__ATOMIC_ACQUIRE)) {
    if(esp_timer_get_time()>startAt+(int64_t)durationUs+2000000) stopInvalid("TASK_TIMEOUT");
    delay(2);
  }
  checkRadio();
  uint32_t pairs=0,joint=0;
  for(unsigned i=0;i<938;i++){
    pairs+=__builtin_popcount(covered[0][i]&covered[1][i]);
    joint+=__builtin_popcount(activeBins[0][i]&activeBins[1][i]);
  }
  if(pairs<28500 || (stage==4 && joint*100u<90u*pairs))stopInvalid("PAIR_COVERAGE");
  for(unsigned c=0;c<2;c++){
    bool active=(mask&(1u<<c))!=0;
    uint32_t n=active?blocks[c]:0;
    if(active && (wrongCore[c] || !n || hashes[c]!=expectedHash(12345u+c,6000ULL*n)))
      stopInvalid("CORE_OR_HASH");
    if(ticksSeen[c]<55000 || ticksSeen[c]>65000) stopInvalid("TICK_COUNT");
    if(active && 100ULL*runTicks[c]<95ULL*ticksSeen[c]) stopInvalid("LOAD_LT_95");
    if(!active && 100ULL*idleTicks[c]<95ULL*ticksSeen[c]) stopInvalid("IDLE_LT_95");
    results[r-1][stage-1][c]={ticksSeen[c],runTicks[c],idleTicks[c],n,active?hashes[c]:0u,pairs,joint};
    Serial.printf("R%u,A%u,C%u,samples=%u,run=%u,idle=%u,batches=%u\n",
      r,stage,c,(unsigned)ticksSeen[c],(unsigned)runTicks[c],(unsigned)idleTicks[c],(unsigned)n);
  }
}
static void setHold(bool on) {
  if(on){
    if(gpio_hold_en(GPIO_NUM_8)!=ESP_OK || gpio_hold_en(GPIO_NUM_12)!=ESP_OK)
      stopInvalid("HOLD");
  } else {
    if(gpio_set_level(GPIO_NUM_8,1)!=ESP_OK ||
       gpio_set_direction(GPIO_NUM_8,GPIO_MODE_OUTPUT)!=ESP_OK ||
       gpio_set_level(GPIO_NUM_12,1)!=ESP_OK ||
       gpio_set_direction(GPIO_NUM_12,GPIO_MODE_OUTPUT_OD)!=ESP_OK)
      stopInvalid("PRELOAD");
    gpio_deep_sleep_hold_dis();
    if(gpio_hold_dis(GPIO_NUM_8)!=ESP_OK || gpio_hold_dis(GPIO_NUM_12)!=ESP_OK)
      stopInvalid("RELEASE");
  }
}
static void printResults() {
  Serial.println("round,stage,core,samples,worker_ticks,idle_ticks,batches90,checksum,paired2ms,joint2ms");
  for(unsigned i=0;i<rounds;i++) for(unsigned j=0;j<4;j++) for(unsigned c=0;c<2;c++){
    const auto &s=results[i][j][c];
    Serial.printf("%u,A%u,%u,%u,%u,%u,%u,%08X,%u,%u\n",i+1,j+1,c,(unsigned)s.samples,
      (unsigned)s.run,(unsigned)s.idle,(unsigned)s.batches,(unsigned)s.check,(unsigned)s.paired,(unsigned)s.joint);
  }
}
static void waitForRun(){
  Serial.println("READY,press PRG once; send L to read previous completed run");
  waitButton(HIGH);
  for(;;){
    if(Serial.available() && Serial.read()=='L'){
      Preferences p;
      bool ok=p.begin("hv3full5",true) && p.getBytesLength("last")==sizeof(results)
           && p.getBytes("last",results,sizeof(results))==sizeof(results);
      p.end();
      if(ok) {Serial.println("LAST_COMPLETED");printResults();}
      else Serial.println("NO_SAVED_RUN");
    }
    if(!digitalRead(0)){delay(35);if(!digitalRead(0))break;}
    delay(10);
  }
  waitButton(HIGH);
}
void setup(){
  const bool woke=esp_reset_reason()==ESP_RST_DEEPSLEEP;
  pinMode(LED_BUILTIN,OUTPUT);digitalWrite(LED_BUILTIN,LOW);
  pinMode(0,INPUT_PULLUP);Serial.begin(115200);
  if(!setCpuFrequencyMhz(240)||ESP.getCpuFreqMHz()!=240)stopInvalid("CPU");
  unsigned r=1;
  if(woke){
    if(esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER ||
       pendingSleep<=token || pendingSleep>token+rounds)stopInvalid("WAKE");
    r=pendingSleep-token+1;pendingSleep=0;
    pinMode(busyPin,INPUT);delay(2);checkRadio();
    setHold(false);delay(20);checkRadio();
    Serial.printf("WAKE,R%u,A6,OK\n",r-1);
    if(r>rounds){
      Preferences p;
      if(!p.begin("hv3full5",false) || p.putBytes("last",results,sizeof(results))!=sizeof(results))
        stopInvalid("SAVE");
      p.end();printResults();Serial.println("DONE,5x6,OK");Serial.flush();return;
    }
  }else{
    gpio_deep_sleep_hold_dis();gpio_hold_dis(GPIO_NUM_8);gpio_hold_dis(GPIO_NUM_12);
    waitForRun();
  }
  if(gpio_set_level(GPIO_NUM_36,1)!=ESP_OK ||
     gpio_set_direction(GPIO_NUM_36,GPIO_MODE_OUTPUT)!=ESP_OK)stopInvalid("VEXT");
  delay(100);configureRadio(true);
  for(unsigned c=0;c<2;c++){
    if(xTaskCreatePinnedToCore(burn,c?"load1":"load0",4096,(void*)(uintptr_t)c,2,&workers[c],c)!=pdPASS)
      stopInvalid("TASK");
  }
  while(__atomic_load_n(&readyMask,__ATOMIC_ACQUIRE)!=3)delay(1);
  for(int c=0;c<2;c++)if(esp_register_freertos_tick_hook_for_cpu(sampleTask,c)!=ESP_OK)
     stopInvalid("HOOK");
  vTaskPrioritySet(NULL,3); // timer checks outrank the pinned load tasks
  for(unsigned s=1;s<=4;s++) awakeTest(r,s);
  vTaskPrioritySet(NULL,1);
  for(int c=0;c<2;c++)esp_deregister_freertos_tick_hook_for_cpu(sampleTask,c);
  flashStage(5);checkRadio();setHold(true);
  if(gpio_hold_en(GPIO_NUM_36)!=ESP_OK)stopInvalid("VEXT_HOLD");
  Serial.printf("BEGIN,R%u,A5,90s\n",r);Serial.flush();
  if(esp_sleep_enable_timer_wakeup(durationUs)!=ESP_OK)stopInvalid("LIGHT_TIMER");
  int64_t t0=esp_timer_get_time();
  if(esp_light_sleep_start()!=ESP_OK || esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER)
     stopInvalid("LIGHT_WAKE");
  int64_t dt=esp_timer_get_time()-t0;
  if(dt<85000000LL||dt>95000000LL)stopInvalid("LIGHT_TIME");
  if(gpio_hold_dis(GPIO_NUM_36)!=ESP_OK)stopInvalid("VEXT_RELEASE");
  checkRadio();
  flashStage(6);checkRadio();
  Serial.printf("BEGIN,R%u,A6,90s\n",r);Serial.flush();
  if(esp_sleep_enable_timer_wakeup(durationUs)!=ESP_OK)stopInvalid("DEEP_TIMER");
  pendingSleep=token+r;gpio_deep_sleep_hold_en();esp_deep_sleep_start();
  stopInvalid("DEEP_RETURN");
}
void loop(){
  digitalWrite(LED_BUILTIN,HIGH);delay(100);
  digitalWrite(LED_BUILTIN,LOW);delay(100);
}
