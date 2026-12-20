// HV3BD5: Heltec WiFi LoRa 32 V3. One PRG press, B1..4 x5 then D1..4 x5.
// Serial 115200: send L after reboot for last run (including partial runs).
// Fast LED = complete. Solid = failure. 1.5 s light-sleep markers excluded.
// B: two fixed-priority ready tasks, fixed CPU mapping. D: no AB, fixed work.
// No WiFi/BT init. SX1262 in cold sleep. Do not change supply mid-run.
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
static void stopInvalid(const char *reason) {
  digitalWrite(LED_BUILTIN, HIGH);
  Serial.printf("BD_FAIL,%s\n",reason);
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
static constexpr uint32_t batchGoal=400000, fullUs=90000000, limitUs=160000000;
static constexpr unsigned words=2500; // 160 s at 2 ms per bit
struct BDCore {
  uint32_t first,last,batches,mid,hash,samples,run,idle;
};
struct BDRow {
  BDCore c[2];
  uint32_t duration,decisions,maxGap,longGaps,credit,denied,paired,joint,flags,markerToStart;
};
static BDRow logRows[4];
static TaskHandle_t workers[2],idles[2];
static volatile uint32_t readyBits=0,pending=0;
static volatile bool armed=false,withAB=false;
static volatile uint32_t t0,jobMask,grant,decisions,credit,prevTick,maxGap,longGaps,denied;
static volatile uint32_t ticksSeen[2],working[2],idleSeen[2];
static DRAM_ATTR uint32_t covered[2][words],activeBins[2][words];
static uint32_t firstUs[2],lastUs[2],batches[2],midCount[2],checksum[2];
static bool badCore[2];
static Preferences storeBD;
static unsigned phaseIndex=0;

// Same-slot AB: bit 0 precedes bit 1. Prepaid slot, no backfilling.
// Parameters also allow a blocked prefix to be tested before measurement.
static uint32_t IRAM_ATTR abPrefix(uint32_t ready,uint32_t &energy,uint32_t harvest,uint32_t cost0,uint32_t cost1){
  uint32_t e=energy+harvest,chosen=0;
  for(unsigned c=0;c<2;c++){
    if(!(ready&(1u<<c)))continue;
    uint32_t cost=c?cost1:cost0;
    if(e<cost)break;
    e-=cost;chosen|=1u<<c;
  }
  energy=e>4?4:e;
  return chosen;
}
static void IRAM_ATTR bdTick(){
  if(!__atomic_load_n(&armed,__ATOMIC_ACQUIRE))return;
  unsigned c=xPortGetCoreID();
  uint32_t now=(uint32_t)esp_timer_get_time();
  uint32_t dt=now-t0; // modulo 2^32, each measurement <160 s
  if(dt>=limitUs)return; // also rejects ticks before start
  if(withAB && c==1 && dt<fullUs){
    uint32_t gap=dt-prevTick;
    if(gap>maxGap)maxGap=gap;
    if(gap>=1500)++longGaps;
    prevTick=dt;
    uint32_t e=credit,mask=jobMask;
    uint32_t selected=abPrefix(mask,e,2,1,1);
    credit=e;
    if(selected!=mask)++denied;
    // Publish timestamp + both grants in a single aligned 32-bit word.
    __atomic_store_n(&grant,((dt+1u)<<2)|selected,__ATOMIC_RELEASE);
    ++decisions;
  }
  if((withAB || !jobMask) && (dt<15000000u || dt>=75000000u))return;
  TaskHandle_t h=xTaskGetCurrentTaskHandle();
  unsigned k=dt/2000u,bitMask=1u<<(k%32);
  covered[c][k/32]|=bitMask;
  ++ticksSeen[c];
  if(h==workers[c]){++working[c];activeBins[c][k/32]|=bitMask;}
  if(h==idles[c])++idleSeen[c];
}
static uint32_t expectedHash(uint32_t seed,uint64_t n){
  uint32_t a=1664525u,b=1013904223u;
  while(n){
    if(n&1)seed=seed*a+b;
    b=b*(a+1u);a*=a;n>>=1;
  }
  return seed;
}
static void burn(void* arg){
  const unsigned c=(uintptr_t)arg;
  idles[c]=xTaskGetIdleTaskHandle();
  __atomic_fetch_or(&readyBits,1u<<c,__ATOMIC_RELEASE);
  for(;;){
    ulTaskNotifyTake(pdTRUE,portMAX_DELAY);
    const uint32_t base=t0;
    const bool b=withAB;
    uint32_t n=0,m=0,v=12345u+c,start=0,end=0,nextYield=500000;
    bool wrong=false;
    while((int32_t)((uint32_t)esp_timer_get_time()-base)<-1500)vTaskDelay(1);
    for(;;){
      uint32_t dt=(uint32_t)esp_timer_get_time()-base;
      if((int32_t)dt<0)continue;
      if(dt>=limitUs || (b && dt>=fullUs))break;
      if(dt>=nextYield){vTaskDelay(2);nextYield+=500000;continue;}
      if(b){
        uint32_t g=__atomic_load_n(&grant,__ATOMIC_ACQUIRE);
        if(!(g&(1u<<c)))continue;
        int32_t age=(int32_t)(dt+1u-(g>>2));
        if(age<0 || age>=1000)continue;
      }
      if(!n)start=dt;
      wrong|=(unsigned)xPortGetCoreID()!=c;
      for(int j=0;j<6000;j++){
        v=v*1664525u+1013904223u;
        asm volatile("" : "+r"(v));
      }
      ++n;
      end=(uint32_t)esp_timer_get_time()-base;
      if(dt>=15000000u && end<=75000000u)++m;
      if(!b && n==batchGoal)break;
    }
    firstUs[c]=start;lastUs[c]=end;batches[c]=n;midCount[c]=m;
    checksum[c]=v;badCore[c]=wrong;
    __atomic_fetch_and(&pending,~(1u<<c),__ATOMIC_ACQ_REL);
  }
}
static void dumpRound(unsigned group){
  for(unsigned j=0;j<4;j++){
    const auto &r=logRows[j];
    for(unsigned c=0;c<2;c++){
      const auto &w=r.c[c];
      Serial.printf("%c,%u,%u,%u,%u,%u,%u,%u,%u,%u,%08X,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",
        group<5?'B':'D',group%5+1,j+1,c,(unsigned)r.markerToStart,(unsigned)r.duration,
        (unsigned)w.first,(unsigned)w.last,(unsigned)w.batches,(unsigned)w.mid,(unsigned)w.hash,
        (unsigned)w.samples,(unsigned)w.run,(unsigned)w.idle,(unsigned)r.paired,(unsigned)r.joint,
        (unsigned)r.decisions,(unsigned)r.maxGap,(unsigned)r.longGaps,(unsigned)r.denied,
        (unsigned)r.credit,(unsigned)r.flags,group*4+j+1);
    }
  }
}
static void readLog(){
  if(!storeBD.begin("hv3bd5a",true)){Serial.println("NO_LOG");return;}
  unsigned g=storeBD.getUInt("count",0);
  Serial.printf("BD_LOG,groups=%u/10,fail_at=%u\n",g,storeBD.getUInt("failed",0));
  Serial.println("mode,round,stage,core,marker_to_start_us,duration_us,first_us,last_us,batches,mid60,hash,samples,worker,idle,paired2ms,joint2ms,decisions,max_gap_us,gaps_ge1500,denied,credit,flags,seq");
  for(unsigned i=0;i<g && i<10;i++){
    char key[]="r0";key[1]+=(char)i;
    if(storeBD.getBytes(key,logRows,sizeof(logRows))!=sizeof(logRows)){Serial.println("READ_ERROR");break;}
    dumpRound(i);
  }
  storeBD.end();Serial.println("END_LOG");
}
static void waitForRun(){
  Serial.println("READY,HV3BD5,press PRG once or send L");
  waitButton(HIGH);
  for(;;){
    if(Serial.available() && Serial.read()=='L')readLog();
    if(!digitalRead(0)){delay(35);if(!digitalRead(0))break;}
    delay(10);
  }
  waitButton(HIGH);
}
static void failBD(const char* reason){
  __atomic_store_n(&armed,false,__ATOMIC_RELEASE);
  storeBD.putUInt("failed",phaseIndex);
  stopInvalid(reason);
}
static void checkRadioBD(){
  if(!digitalRead(busyPin))failBD("BUSY");
}
static void measureBD(unsigned group,unsigned j){
  phaseIndex=group*4+j+1;
  withAB=group<5; jobMask=j;
  const bool timed=withAB || j==0;
  BDRow &r=logRows[j];memset(&r,0,sizeof(r));
  flashStage((withAB?1:5)+j);
  if(ESP.getCpuFreqMHz()!=240)failBD("FREQ");
  checkRadioBD();
  memset(covered,0,sizeof(covered));memset(activeBins,0,sizeof(activeBins));
  for(int c=0;c<2;c++)ticksSeen[c]=working[c]=idleSeen[c]=0;
  grant=decisions=credit=prevTick=maxGap=longGaps=denied=0;
  Serial.printf("BEGIN,%u\n",phaseIndex);Serial.flush();
  // A repeatable low-current sync marker on the EKA trace before each stage.
  if(esp_sleep_enable_timer_wakeup(1500000ULL)!=ESP_OK ||
     esp_light_sleep_start()!=ESP_OK) failBD("MARK");
  uint32_t wake=(uint32_t)esp_timer_get_time();
  if(esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER)failBD("MARK_WAKE");
  checkRadioBD();
  delay(1950);
  t0=(uint32_t)esp_timer_get_time()+50000u;
  r.markerToStart=t0-wake;
  __atomic_store_n(&pending,j,__ATOMIC_RELEASE);
  __atomic_store_n(&armed,true,__ATOMIC_RELEASE);
  for(unsigned c=0;c<2;c++)if(j&(1u<<c))xTaskNotifyGive(workers[c]);
  for(;;){
    int32_t elapsed=(int32_t)((uint32_t)esp_timer_get_time()-t0);
    if(elapsed>=(int32_t)limitUs+1000000)failBD("TIMEOUT");
    if((!timed || elapsed>=(int32_t)fullUs) && !__atomic_load_n(&pending,__ATOMIC_ACQUIRE))break;
    vTaskDelay(10); // same polling cadence as Full5. Workers timestamp their own finish.
  }
  __atomic_store_n(&armed,false,__ATOMIC_RELEASE);
  delay(5);checkRadioBD();
  r.duration=timed?fullUs:0;
  for(unsigned c=0;c<2;c++){
    bool active=(j&(1u<<c))!=0;
    BDCore &w=r.c[c];
    if(active){
      if(!batches[c] || badCore[c] || (!withAB && batches[c]!=batchGoal)
        || checksum[c]!=expectedHash(12345u+c,6000ULL*batches[c]))failBD("WORK");
      w.first=firstUs[c];w.last=lastUs[c];w.batches=batches[c];w.mid=midCount[c];w.hash=checksum[c];
      if(!timed && w.last>r.duration)r.duration=w.last;
    }
    w.samples=ticksSeen[c];w.run=working[c];w.idle=idleSeen[c];
    if(!w.samples || (active?w.run:w.idle)*100ULL<95ULL*w.samples)r.flags|=1u<<c;
    if(timed && (w.samples<55000 || w.samples>65000))r.flags|=4;
  }
  for(unsigned k=0;k<words;k++){
    r.paired+=__builtin_popcount(covered[0][k]&covered[1][k]);
    r.joint+=__builtin_popcount(activeBins[0][k]&activeBins[1][k]);
  }
  if(j==3 && (!r.paired || 100u*r.joint<90u*r.paired))r.flags|=8;
  r.decisions=decisions;r.maxGap=maxGap;r.longGaps=longGaps;r.denied=denied;r.credit=credit;
  if(withAB && (decisions!=90000 || denied || longGaps))r.flags|=16;
  if(!withAB && decisions)failBD("AB_ON_D");
  Serial.printf("END,%u,flags=%u\n",phaseIndex,(unsigned)r.flags);Serial.flush();
  delay(2000);
}
void setup(){
  pinMode(LED_BUILTIN,OUTPUT);digitalWrite(LED_BUILTIN,LOW);
  pinMode(0,INPUT_PULLUP);Serial.begin(115200);
  if(!setCpuFrequencyMhz(240)||ESP.getCpuFreqMHz()!=240)stopInvalid("CPU");
  waitForRun();
  if(!storeBD.begin("hv3bd5a",false) || !storeBD.putUInt("count",0) || !storeBD.putUInt("failed",0))
    stopInvalid("NVS");
  uint32_t test=0;
  if(abPrefix(3,test,1,2,1)!=0 || test!=1 || abPrefix(3,test,0,1,1)!=1 || test!=0)
    stopInvalid("AB_TEST");
  if(gpio_set_level(GPIO_NUM_36,1)!=ESP_OK ||
     gpio_set_direction(GPIO_NUM_36,GPIO_MODE_OUTPUT)!=ESP_OK)stopInvalid("VEXT");
  delay(100);configureRadio(true);
  if(gpio_hold_en(GPIO_NUM_8)!=ESP_OK || gpio_hold_en(GPIO_NUM_12)!=ESP_OK ||
     gpio_hold_en(GPIO_NUM_36)!=ESP_OK)stopInvalid("HOLD");
  for(unsigned c=0;c<2;c++)
    if(xTaskCreatePinnedToCore(burn,c?"load1":"load0",4096,(void*)(uintptr_t)c,2,&workers[c],c)!=pdPASS)
      stopInvalid("TASK");
  while(__atomic_load_n(&readyBits,__ATOMIC_ACQUIRE)!=3)delay(1);
  for(int c=0;c<2;c++)if(esp_register_freertos_tick_hook_for_cpu(bdTick,c)!=ESP_OK)stopInvalid("HOOK");
  vTaskPrioritySet(NULL,3);
  for(unsigned g=0;g<10;g++){
    for(unsigned j=0;j<4;j++)measureBD(g,j);
    char key[]="r0";key[1]+=(char)g;
    if(storeBD.putBytes(key,logRows,sizeof(logRows))!=sizeof(logRows) ||
       !storeBD.putUInt("count",g+1))failBD("SAVE");
    dumpRound(g);Serial.flush();
  }
  storeBD.end();
  for(int c=0;c<2;c++)esp_deregister_freertos_tick_hook_for_cpu(bdTick,c);
  vTaskPrioritySet(NULL,1);
  Serial.println("DONE,40,read L and check flags");Serial.flush();
}
void loop(){
  digitalWrite(LED_BUILTIN,HIGH);delay(100);
  digitalWrite(LED_BUILTIN,LOW);delay(100);
}
