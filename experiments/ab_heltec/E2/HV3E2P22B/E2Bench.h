#pragma once
// HV3E2P22B v2. Heltec WiFi LoRa 32 V3, USB CDC on boot disabled.
// Adapted from the supplied Heltec/E2 Retest, Retime, Energy and HV3BD5.
// PRG once, only stages 1..22, overwrites hv3e2p22 experiment log on PRG. UART 115200 L after reset. No serial in windows.
// 1.5 s light sleep ends ~2 s before each stage. Analyze [15,75) s.
// Each row is committed after measurement. A new run resets the log index.
#include <Arduino.h>
#include <atomic>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <string.h>
#include <Preferences.h>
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
static Preferences *errorStore=nullptr;
static std::atomic<bool> recordedError{false};
static void stopInvalid(const char *reason) {
  digitalWrite(LED_BUILTIN, HIGH);
  if(errorStore && !recordedError.exchange(true))errorStore->putBytes("error",reason,strlen(reason)+1);
  Serial.printf("E2_FAIL,%s\n",reason);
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

#if !configUSE_PREEMPTION
#error "FreeRTOS preemption required"
#endif
#if ARDUINO_USB_CDC_ON_BOOT
#error "Disable USB CDC On Boot, use the board UART"
#endif

struct Mig {
static Mig *self;
static constexpr unsigned coreCount = 2;
static constexpr unsigned cpuMHz = 240;
static constexpr BaseType_t controllerCore = 1;
static constexpr UBaseType_t controllerPriority = 3;
static constexpr UBaseType_t sourcePriority = 4;
static constexpr UBaseType_t resumePriority = 5;
static constexpr int buttonPin = 0;  // PRG
static constexpr int64_t debounceUs = 30000;
static constexpr unsigned periodMs = 20;
static constexpr int64_t periodUs = periodMs * 1000;
static constexpr TickType_t periodTicks = pdMS_TO_TICKS(periodMs);
static constexpr TickType_t handoffTimeout = 1 + pdMS_TO_TICKS(100);
static constexpr unsigned eventsPerPeriod = 128;
static constexpr unsigned eventsPer60s = (60000 / periodMs) * eventsPerPeriod;
static constexpr unsigned pairCount = 10;
static constexpr unsigned workPerPiece = 64;
static constexpr unsigned seedCount = 16;

static_assert(periodTicks > 0 && (periodMs * configTICK_RATE_HZ) % 1000 == 0,
              "The power measurement period must contain a whole number of ticks.");
static_assert(eventsPerPeriod % coreCount == 0, "Use equally many events from both cores.");

enum class Mode : unsigned { Same, Cross };
enum class Command { None, Run, Dump, Unknown };

struct Request {
  unsigned source;
  unsigned destination;
  uint32_t seed;
};

struct Checkpoint {
  unsigned source;
  unsigned destination;
  uint32_t state;
  int64_t savedAtUs;
};

struct Outcome {
  uint32_t ticket;
  unsigned source;
  unsigned destination;
  uint32_t checksum;
  unsigned startUs;
  unsigned finishUs;
};

struct RouteStats {
  unsigned count = 0;
  unsigned startMinUs = UINT32_MAX;
  unsigned startMaxUs = 0;
  unsigned finishMinUs = UINT32_MAX;
  unsigned finishMaxUs = 0;
  uint64_t startSumUs = 0;
  uint64_t finishSumUs = 0;
};

struct BatchStats {
  RouteStats route[coreCount];
  int64_t elapsedUs = 0;
};

struct PairStats {
  BatchStats same;
  BatchStats cross;
};

// Only the controller starts a job, after the previous completion arrives.
// The notification identifies the job, and the release/acquire pair publishes
// its data before the consumer reads the corresponding shared structure.
Request request{};
Checkpoint checkpoint{};
std::atomic<uint32_t> requestTicket{0};
std::atomic<uint32_t> checkpointTicket{0};
uint32_t nextTicket = 0;
unsigned coreIds[coreCount] = {0, 1};
TaskHandle_t sources[coreCount]{};
TaskHandle_t continuations[coreCount]{};
QueueHandle_t outcomes = nullptr;
uint32_t seeds[seedCount]{};
uint32_t expectedChecksums[seedCount]{};
PairStats pairs[pairCount]{};
bool timingReady = false;
unsigned destinationCore(Mode mode, unsigned source) {
  return mode == Mode::Same ? source : 1u - source;
}

__attribute__((noinline)) uint32_t runFixedWork(unsigned iterations, uint32_t seed) {
  volatile uint32_t state = seed;
  for (unsigned step = 0; step < iterations; ++step) {
    state = state * 1664525u + 1013904223u;
  }
  return state;
}

uint32_t waitForJob() {
  uint32_t ticket = 0;
  if (xTaskNotifyWait(0, UINT32_MAX, &ticket, portMAX_DELAY) != pdTRUE) {
    stopInvalid("NOTIFICATION_WAIT");
  }
  return ticket;
}

void sourceTask(void *argument) {
  const unsigned expectedCore = *static_cast<const unsigned *>(argument);
  for (;;) {
    const uint32_t ticket = waitForJob();
    if (requestTicket.load(std::memory_order_acquire) != ticket) stopInvalid("REQUEST_TICKET");
    const Request job = request;
    const unsigned core = xPortGetCoreID();
    if (core != expectedCore || job.source != core) stopInvalid("SOURCE_CORE");
    if (job.destination >= coreCount) stopInvalid("DESTINATION");

    const uint32_t state = runFixedWork(workPerPiece, job.seed);
    checkpoint = {core, job.destination, state, esp_timer_get_time()};
    checkpointTicket.store(ticket, std::memory_order_release);
    if (xTaskNotify(continuations[job.destination], ticket, eSetValueWithoutOverwrite) != pdPASS) {
      stopInvalid("CONTINUATION_NOTIFY");
    }
  }
}

void continuationTask(void *argument) {
  const unsigned expectedCore = *static_cast<const unsigned *>(argument);
  for (;;) {
    const uint32_t ticket = waitForJob();
    if (checkpointTicket.load(std::memory_order_acquire) != ticket) stopInvalid("CHECKPOINT_TICKET");
    const Checkpoint saved = checkpoint;
    uint32_t state = saved.state;
    asm volatile("" : "+r"(state) : : "memory");
    const int64_t resumedAtUs = esp_timer_get_time();
    const uint32_t output = runFixedWork(workPerPiece, state);
    const int64_t finishedAtUs = esp_timer_get_time();
    const unsigned core = xPortGetCoreID();
    if (core != expectedCore || core != saved.destination) stopInvalid("CONTINUATION_CORE");
    if (resumedAtUs < saved.savedAtUs || finishedAtUs < resumedAtUs ||
        finishedAtUs - saved.savedAtUs > UINT32_MAX) {
      stopInvalid("INVALID_TIMESTAMPS");
    }
    const Outcome result{ticket, saved.source, core, output,
                         static_cast<unsigned>(resumedAtUs - saved.savedAtUs),
                         static_cast<unsigned>(finishedAtUs - saved.savedAtUs)};
    if (xQueueSend(outcomes, &result, 0) != pdPASS) stopInvalid("OUTCOME_QUEUE_FULL");
  }
}

Outcome runHandoff(Mode mode, unsigned index) {
  const unsigned source = index % coreCount;
  const unsigned destination = destinationCore(mode, source);
  const unsigned seedIndex = (index / coreCount) % seedCount;
  const uint32_t ticket = ++nextTicket;
  request = {source, destination, seeds[seedIndex]};
  requestTicket.store(ticket, std::memory_order_release);
  if (xTaskNotify(sources[source], ticket, eSetValueWithoutOverwrite) != pdPASS) stopInvalid("SOURCE_NOTIFY");

  Outcome result{};
  if (xQueueReceive(outcomes, &result, handoffTimeout) != pdPASS) stopInvalid("HANDOFF_TIMEOUT");
  if (result.ticket != ticket || result.source != source || result.destination != destination) {
    stopInvalid("UNEXPECTED_ROUTE");
  }
  if (result.checksum != expectedChecksums[seedIndex]) stopInvalid("WORK_CHECKSUM");
  return result;
}

void addOutcome(RouteStats &stats, const Outcome &outcome) {
  ++stats.count;
  stats.startSumUs += outcome.startUs;
  stats.finishSumUs += outcome.finishUs;
  if (outcome.startUs < stats.startMinUs) stats.startMinUs = outcome.startUs;
  if (outcome.startUs > stats.startMaxUs) stats.startMaxUs = outcome.startUs;
  if (outcome.finishUs < stats.finishMinUs) stats.finishMinUs = outcome.finishUs;
  if (outcome.finishUs > stats.finishMaxUs) stats.finishMaxUs = outcome.finishUs;
}

void runBatch(Mode mode, BatchStats *stats) {
  const int64_t startedAtUs = stats != nullptr ? esp_timer_get_time() : 0;
  for (unsigned event = 0; event < eventsPerPeriod; ++event) {
    const Outcome result = runHandoff(mode, event);
    if (stats != nullptr) addOutcome(stats->route[result.source], result);
  }
  if (stats != nullptr) stats->elapsedUs = esp_timer_get_time() - startedAtUs;
}

void measureTiming() {
  timingReady = false;
  runBatch(Mode::Same, nullptr);
  runBatch(Mode::Cross, nullptr);
  for (unsigned index = 0; index < pairCount; ++index) {
    PairStats &pair = pairs[index];
    pair = PairStats{};
    const bool sameFirst = index % 2 == 0;
    for (unsigned order = 0; order < 2; ++order) {
      vTaskDelay(1);
      const bool same = order == 0 ? sameFirst : !sameFirst;
      runBatch(same ? Mode::Same : Mode::Cross, same ? &pair.same : &pair.cross);
    }
  }
  timingReady = true;
}

void init(){self=this;
  for (unsigned index = 0; index < seedCount; ++index) {
    seeds[index] = 0xA53C900Du + index * 0x9E3779B9u;
    expectedChecksums[index] = runFixedWork(2 * workPerPiece, seeds[index]);
  }
  outcomes = xQueueCreate(1, sizeof(Outcome));
  if (outcomes == nullptr) stopInvalid("OUTCOME_QUEUE_CREATE");
  for (unsigned core = 0; core < coreCount; ++core) {
    if (xTaskCreatePinnedToCore([](void *arg){self->continuationTask(arg);}, "MigrationResume", 3072, &coreIds[core],
                                resumePriority, &continuations[core], core) != pdPASS) {
      stopInvalid("CONTINUATION_TASK_CREATE");
    }
    if (xTaskCreatePinnedToCore([](void *arg){self->sourceTask(arg);}, "MigrationSource", 3072, &coreIds[core],
                                sourcePriority, &sources[core], core) != pdPASS) {
      stopInvalid("SOURCE_TASK_CREATE");
    }
  }
}
};
Mig *Mig::self=nullptr;
Mig mig;

struct Pre {
static Pre *self;
static constexpr unsigned cpuMHz = 240;
static constexpr BaseType_t workerCore = 1;
static constexpr UBaseType_t controllerPriority = 3;
static constexpr UBaseType_t deferredPriority = 4;
static constexpr UBaseType_t firstPriority = 5;
static constexpr UBaseType_t preemptingPriority = 6;
static constexpr int buttonPin = 0;  // PRG
static constexpr int64_t debounceUs = 30000;
static constexpr unsigned periodMs = 20;
static constexpr int64_t periodUs = periodMs * 1000;
static constexpr TickType_t periodTicks = pdMS_TO_TICKS(periodMs);
static constexpr TickType_t eventTimeout = 1 + pdMS_TO_TICKS(100);
static constexpr unsigned eventsPerPeriod = 128;
static constexpr unsigned eventsPer60s = (60000 / periodMs) * eventsPerPeriod;
static constexpr unsigned pairCount = 10;
static constexpr unsigned workPerPiece = 64;
static constexpr unsigned seedCount = 16;

static_assert(periodTicks > 0 && (periodMs * configTICK_RATE_HZ) % 1000 == 0,
              "The recording period must contain a whole number of ticks.");
static_assert(preemptingPriority < configMAX_PRIORITIES, "Worker priority is out of range.");
static_assert(eventsPerPeriod % seedCount == 0, "Replay the same inputs in every batch.");

enum class Mode : unsigned { Base, Preempt };
enum class Command { None, Run, Dump, Unknown };
enum class Role : unsigned { First, Second };
enum class FirstPhase : unsigned { BeforeCheckpoint, AtCheckpoint, PastCheckpoint, Finished };

struct WorkInput {
  uint32_t firstSeed;
  uint32_t secondSeed;
  uint32_t expectedFirst;
  uint32_t expectedSecond;
};

struct JobTrace {
  uint32_t ticket;
  Role role;
  FirstPhase observedPhase;
  uint32_t checksum;
  int64_t startedUs;
  int64_t releasedUs;
  int64_t continuedUs;
  int64_t finishedUs;
};

struct EventTiming {
  unsigned totalUs;
  unsigned secondWorkUs;
  unsigned activateUs;
  unsigned resumeUs;
  bool preempted;
};

struct BatchStats {
  unsigned count = 0;
  unsigned preemptions = 0;
  unsigned totalMinUs = UINT32_MAX;
  unsigned totalMaxUs = 0;
  uint64_t totalSumUs = 0;
  uint64_t secondWorkSumUs = 0;
  uint64_t activateSumUs = 0;
  uint64_t resumeSumUs = 0;
  int64_t elapsedUs = 0;
};

struct PairStats {
  BatchStats base;
  BatchStats preempt;
};

TaskHandle_t firstWorker = nullptr;
TaskHandle_t secondWorker = nullptr;
QueueHandle_t traces = nullptr;
WorkInput inputs[seedCount]{};
std::atomic<FirstPhase> firstPhase{FirstPhase::BeforeCheckpoint};
uint32_t nextTicket = 0;
PairStats pairs[pairCount]{};
bool timingReady = false;
__attribute__((noinline)) uint32_t runFixedWork(unsigned iterations, uint32_t seed) {
  volatile uint32_t state = seed;
  for (unsigned step = 0; step < iterations; ++step) {
    state = state * 1664525u + 1013904223u;
  }
  return state;
}

uint32_t waitForJob() {
  uint32_t ticket = 0;
  if (xTaskNotifyWait(0, UINT32_MAX, &ticket, portMAX_DELAY) != pdTRUE) stopInvalid("NOTIFICATION_WAIT");
  return ticket;
}

const WorkInput &inputFor(uint32_t ticket) {
  return inputs[ticket % seedCount];
}

void firstTask(void *) {
  if (xPortGetCoreID() != workerCore) stopInvalid("FIRST_WORKER_CORE");
  for (;;) {
    const uint32_t ticket = waitForJob();
    const int64_t startedUs = esp_timer_get_time();
    const uint32_t state = runFixedWork(workPerPiece, inputFor(ticket).firstSeed);
    firstPhase.store(FirstPhase::AtCheckpoint, std::memory_order_release);
    const int64_t releasedUs = esp_timer_get_time();
    if (xTaskNotify(secondWorker, ticket, eSetValueWithoutOverwrite) != pdPASS) {
      stopInvalid("SECOND_WORKER_NOTIFY");
    }
    const int64_t continuedUs = esp_timer_get_time();
    firstPhase.store(FirstPhase::PastCheckpoint, std::memory_order_release);
    const uint32_t output = runFixedWork(workPerPiece, state);
    firstPhase.store(FirstPhase::Finished, std::memory_order_release);
    const JobTrace result{ticket, Role::First, FirstPhase::BeforeCheckpoint, output,
                          startedUs, releasedUs, continuedUs, esp_timer_get_time()};
    if (xQueueSend(traces, &result, 0) != pdPASS) stopInvalid("TRACE_QUEUE_FULL");
  }
}

void secondTask(void *) {
  if (xPortGetCoreID() != workerCore) stopInvalid("SECOND_WORKER_CORE");
  for (;;) {
    const uint32_t ticket = waitForJob();
    const int64_t startedUs = esp_timer_get_time();
    const FirstPhase observed = firstPhase.load(std::memory_order_acquire);
    const uint32_t output = runFixedWork(workPerPiece, inputFor(ticket).secondSeed);
    const JobTrace result{ticket, Role::Second, observed, output,
                          startedUs, 0, 0, esp_timer_get_time()};
    if (xQueueSend(traces, &result, 0) != pdPASS) stopInvalid("TRACE_QUEUE_FULL");
  }
}

void configureMode(Mode mode) {
  const UBaseType_t priority = mode == Mode::Preempt ? preemptingPriority : deferredPriority;
  vTaskPrioritySet(secondWorker, priority);
  if (uxTaskPriorityGet(secondWorker) != priority) stopInvalid("WORKER_PRIORITY");
}

EventTiming validateTrace(Mode mode, uint32_t ticket, const JobTrace &earlier, const JobTrace &later) {
  const bool preempted = mode == Mode::Preempt;
  const JobTrace &first = preempted ? later : earlier;
  const JobTrace &second = preempted ? earlier : later;
  if (first.ticket != ticket || second.ticket != ticket ||
      first.role != Role::First || second.role != Role::Second) {
    stopInvalid("TRACE_ORDER_OR_TICKET");
  }
  const WorkInput &input = inputFor(ticket);
  if (first.checksum != input.expectedFirst || second.checksum != input.expectedSecond) {
    stopInvalid("WORK_CHECKSUM");
  }
  if (first.startedUs > first.releasedUs || first.releasedUs > first.continuedUs ||
      first.continuedUs > first.finishedUs || first.releasedUs > second.startedUs ||
      second.startedUs > second.finishedUs) {
    stopInvalid("INVALID_TIMESTAMPS");
  }
  if (preempted) {
    if (second.observedPhase != FirstPhase::AtCheckpoint || second.finishedUs > first.continuedUs) {
      stopInvalid("PREEMPTION_ORDER");
    }
  } else if (second.observedPhase != FirstPhase::Finished || first.finishedUs > second.startedUs) {
    stopInvalid("BASELINE_ORDER");
  }

  const int64_t totalUs = later.finishedUs - first.startedUs;
  if (totalUs <= 0 || totalUs > UINT32_MAX) stopInvalid("INVALID_EVENT_DURATION");
  const unsigned activateUs = preempted ? static_cast<unsigned>(second.startedUs - first.releasedUs) : 0;
  const unsigned resumeUs = preempted ? static_cast<unsigned>(first.continuedUs - second.finishedUs) : 0;
  return {static_cast<unsigned>(totalUs), static_cast<unsigned>(second.finishedUs - second.startedUs),
          activateUs, resumeUs, preempted};
}

EventTiming runEvent(Mode mode) {
  const uint32_t ticket = ++nextTicket;
  firstPhase.store(FirstPhase::BeforeCheckpoint, std::memory_order_relaxed);
  if (xTaskNotify(firstWorker, ticket, eSetValueWithoutOverwrite) != pdPASS) stopInvalid("FIRST_WORKER_NOTIFY");
  JobTrace earlier{};
  JobTrace later{};
  if (xQueueReceive(traces, &earlier, eventTimeout) != pdPASS ||
      xQueueReceive(traces, &later, eventTimeout) != pdPASS) {
    stopInvalid("EVENT_TIMEOUT");
  }
  return validateTrace(mode, ticket, earlier, later);
}

void accumulate(BatchStats &stats, const EventTiming &event) {
  ++stats.count;
  if (event.preempted) ++stats.preemptions;
  if (event.totalUs < stats.totalMinUs) stats.totalMinUs = event.totalUs;
  if (event.totalUs > stats.totalMaxUs) stats.totalMaxUs = event.totalUs;
  stats.totalSumUs += event.totalUs;
  stats.secondWorkSumUs += event.secondWorkUs;
  stats.activateSumUs += event.activateUs;
  stats.resumeSumUs += event.resumeUs;
}

void runBatch(Mode mode, BatchStats *stats) {
  const int64_t startedUs = stats != nullptr ? esp_timer_get_time() : 0;
  for (unsigned index = 0; index < eventsPerPeriod; ++index) {
    const EventTiming event = runEvent(mode);
    if (stats != nullptr) accumulate(*stats, event);
  }
  if (stats != nullptr) stats->elapsedUs = esp_timer_get_time() - startedUs;
}

void measureTiming() {
  timingReady = false;
  configureMode(Mode::Base);
  runBatch(Mode::Base, nullptr);
  configureMode(Mode::Preempt);
  runBatch(Mode::Preempt, nullptr);
  for (unsigned index = 0; index < pairCount; ++index) {
    PairStats &pair = pairs[index];
    pair = PairStats{};
    const bool baseFirst = index % 2 == 0;
    for (unsigned order = 0; order < 2; ++order) {
      vTaskDelay(1);
      const bool base = order == 0 ? baseFirst : !baseFirst;
      const Mode mode = base ? Mode::Base : Mode::Preempt;
      configureMode(mode);
      runBatch(mode, base ? &pair.base : &pair.preempt);
    }
  }
  timingReady = true;
}

void init(){self=this;
  for (unsigned index = 0; index < seedCount; ++index) {
    const uint32_t first = 0xA53C900Du + index * 0x9E3779B9u;
    const uint32_t second = first ^ 0xC001CAFEu;
    inputs[index] = {first, second, runFixedWork(2 * workPerPiece, first),
                     runFixedWork(workPerPiece, second)};
  }
  traces = xQueueCreate(2, sizeof(JobTrace));
  if (traces == nullptr) stopInvalid("TRACE_QUEUE_CREATE");
  if (xTaskCreatePinnedToCore([](void *arg){self->secondTask(arg);}, "PreemptionHigh", 3072, nullptr,
                              deferredPriority, &secondWorker, workerCore) != pdPASS) {
    stopInvalid("SECOND_WORKER_CREATE");
  }
  if (xTaskCreatePinnedToCore([](void *arg){self->firstTask(arg);}, "PreemptionLow", 3072, nullptr,
                              firstPriority, &firstWorker, workerCore) != pdPASS) {
    stopInvalid("FIRST_WORKER_CREATE");
  }
}
};
Pre *Pre::self=nullptr;
Pre pre;
struct Decision {
static constexpr unsigned cpuMHz = 240;
static constexpr BaseType_t timingCore = 1;
static constexpr UBaseType_t timingPriority = 3;
static constexpr unsigned logicalCores = 2;
static constexpr unsigned taskCount = 6;
static constexpr unsigned windowSteps = 250;
static constexpr unsigned releaseCutoff = 180;
static constexpr int harvestByStep[] = {3, 3, 9, 9};
static constexpr unsigned harvestPeriod = sizeof(harvestByStep) / sizeof(harvestByStep[0]);
static constexpr unsigned pairCount = 50;
static constexpr unsigned repetitions = 8;
static constexpr unsigned decisionsPerBatch = windowSteps * repetitions;
static constexpr uint32_t hashSeed = 2166136261u;

struct TaskDefinition {
  unsigned period;
  int work;
  unsigned offset;
  int energyCost;
};

static constexpr TaskDefinition tasks[taskCount] = {
    {20, 5, 0, 4}, {30, 8, 0, 3}, {40, 11, 0, 3},
    {60, 14, 5, 2}, {80, 16, 10, 2}, {100, 20, 15, 1},
};

struct Selection {
  int task[logicalCores];
  unsigned count;
  int energyLeft;
  unsigned deniedMask;
};

struct DecisionInput {
  unsigned readyMask;
  int budget;
  Selection cached;
};

using Decide = Selection (*)(unsigned, int, const Selection &);

struct Batch {
  int64_t durationUs;
  unsigned count;
  uint32_t checksum;
};

struct Pair {
  Batch baseline;
  Batch ab;
};

DecisionInput snapshots[windowSteps];
Pair pairs[pairCount];
uint32_t inputChecksum = hashSeed;
uint32_t expectedChecksum = hashSeed;
TaskHandle_t measurementTask = nullptr;
unsigned completedPairs = 0;
const char *runError = nullptr;
bool reportReady = false;

static Selection selectAB(unsigned readyMask, int budget, const Selection &) {
  Selection selected{{-1, -1}, 0, budget, 0};
  for (unsigned task = 0; task < taskCount && selected.count < logicalCores; ++task) {
    if ((readyMask & (1u << task)) == 0) continue;
    if (tasks[task].energyCost > selected.energyLeft) {
      selected.deniedMask |= 1u << task;
      break;
    }
    selected.task[selected.count++] = static_cast<int>(task);
    selected.energyLeft -= tasks[task].energyCost;
  }
  return selected;
}

static Selection readCached(unsigned, int, const Selection &cached) {
  return cached;
}

uint32_t hashWord(uint32_t hash, uint32_t value) {
  return (hash ^ value) * 16777619u;
}

uint32_t hashSelection(uint32_t hash, const Selection &selection) {
  hash = hashWord(hash, static_cast<uint32_t>(selection.task[0]));
  hash = hashWord(hash, static_cast<uint32_t>(selection.task[1]));
  hash = hashWord(hash, selection.count);
  hash = hashWord(hash, static_cast<uint32_t>(selection.energyLeft));
  return hashWord(hash, selection.deniedMask);
}

bool prepareSnapshots() {
  int remaining[taskCount]{};
  unsigned selectedCounts[logicalCores + 1]{};
  unsigned releasedJobs = 0;
  int energy = 0;
  inputChecksum = hashSeed;
  expectedChecksum = hashSeed;

  for (unsigned step = 0; step < windowSteps; ++step) {
    auto &input = snapshots[step];
    input.readyMask = 0;
    for (unsigned task = 0; task < taskCount; ++task) {
      const auto &definition = tasks[task];
      if (step < releaseCutoff && step >= definition.offset &&
          (step - definition.offset) % definition.period == 0) {
        if (remaining[task] > 0) return false;
        remaining[task] = definition.work;
        ++releasedJobs;
      }
      if (remaining[task] > 0) input.readyMask |= 1u << task;
    }
    input.budget = energy + harvestByStep[step % harvestPeriod];
    input.cached = selectAB(input.readyMask, input.budget, input.cached);
    inputChecksum = hashWord(inputChecksum, input.readyMask);
    inputChecksum = hashWord(inputChecksum, static_cast<uint32_t>(input.budget));
    ++selectedCounts[input.cached.count];
    energy = input.cached.energyLeft;
    for (unsigned core = 0; core < input.cached.count; ++core) {
      --remaining[input.cached.task[core]];
    }
  }

  // These totals come from the original six-task AB replay.
  if (releasedJobs != 28 || selectedCounts[0] != 78 ||
      selectedCounts[1] != 66 || selectedCounts[2] != 106) {
    return false;
  }
  for (int workLeft : remaining) {
    if (workLeft != 0) return false;
  }
  for (unsigned repeat = 0; repeat < repetitions; ++repeat) {
    for (const auto &input : snapshots) {
      expectedChecksum = hashSelection(expectedChecksum, input.cached);
    }
  }
  return true;
}

// Both decisions use this loop, including the input reads and checksum work.
__attribute__((noinline, noclone)) Batch measureBatch(Decide decide) {
  uint32_t checksum = hashSeed;
  unsigned count = 0;
  const int64_t startUs = esp_timer_get_time();
  for (unsigned repeat = 0; repeat < repetitions; ++repeat) {
    for (const auto &input : snapshots) {
      unsigned readyMask = input.readyMask;
      int budget = input.budget;
      asm volatile("" : "+r"(readyMask), "+r"(budget) : : "memory");
      const Selection selected = decide(readyMask, budget, input.cached);
      checksum = hashSelection(checksum, selected);
      ++count;
    }
  }
  asm volatile("" : "+r"(checksum), "+r"(count) : : "memory");
  const int64_t durationUs = esp_timer_get_time() - startUs;
  return {durationUs, count, checksum};
}

bool validBatch(const Batch &batch) {
  return batch.durationUs > 0 && batch.count == decisionsPerBatch &&
         batch.checksum == expectedChecksum;
}

bool validTimingConfiguration() {
  return xPortGetCoreID() == timingCore && ESP.getCpuFreqMHz() == cpuMHz;
}

void measurePairs() {
  completedPairs = 0;
  runError = nullptr;
  if (!validTimingConfiguration()) {
    runError = "CPU_CORE_OR_FREQUENCY";
    return;
  }
  if (!validBatch(measureBatch(readCached)) || !validBatch(measureBatch(selectAB))) {
    runError = "WARMUP_VALIDATION";
    return;
  }
  for (unsigned index = 0; index < pairCount; ++index) {
    vTaskDelay(1);
    auto &pair = pairs[index];
    if (index % 2 == 0) {
      pair.baseline = measureBatch(readCached);
      pair.ab = measureBatch(selectAB);
    } else {
      pair.ab = measureBatch(selectAB);
      pair.baseline = measureBatch(readCached);
    }
    if (!validBatch(pair.baseline) || !validBatch(pair.ab)) {
      runError = "PAIR_VALIDATION";
      return;
    }
    if (!validTimingConfiguration()) {
      runError = "CPU_CORE_OR_FREQUENCY";
      return;
    }
    ++completedPairs;
  }
}

static constexpr unsigned batchesPerPeriod=10;
bool replayPeriod(Decide decide) {
  for (unsigned batch = 0; batch < batchesPerPeriod; ++batch) {
    if (!validBatch(measureBatch(decide))) return false;
  }
  return true;
}

};
Decision decAB;
constexpr Decision::TaskDefinition Decision::tasks[];
constexpr int Decision::harvestByStep[];

// D: one persistent unpinned worker, two pinned helpers above worker priority.
// Both arms have two activations per job. Controller waits for Blocked before
// each release. Only worker observations determine the measured route.
struct RealMove {
 struct Trace {unsigned id,beginCore,endCore,value; int64_t enter,leave;};
 struct Stats {
   unsigned route[4],wrong,intra,boundary,links;
   uint64_t gap,finish;
 };
 QueueHandle_t results=nullptr;
 TaskHandle_t actor=nullptr,waker[2]{};
 unsigned serialId=0,previous=2;
 static RealMove *self;
 std::atomic<uint32_t> guarded{0},finished{0};
 // Both modes use the same two helper notifications per activation.
 // No critical section: interrupts and higher priority tasks remain enabled.
 // Costs include the guard and synchronization. Do not infer pure TCB cost.
 static void awaitId(std::atomic<uint32_t> &word,unsigned id,const char *why){
   int64_t begin=esp_timer_get_time();
   while(word.load(std::memory_order_acquire)!=id){
     if(esp_timer_get_time()-begin>5000)stopInvalid(why);
   }
 }
 static unsigned waitId(){
   uint32_t v=0;
   if(xTaskNotifyWait(0,UINT32_MAX,&v,portMAX_DELAY)!=pdTRUE)stopInvalid("D_WAIT");
   return v;
 }
 static void dispatch(void* arg){
   const unsigned here=(unsigned)(uintptr_t)arg;
   for(;;){
     unsigned token=waitId(),id=token>>1,target=token&1;
     if((unsigned)xPortGetCoreID()!=here)stopInvalid("D_PIN");
     if(here!=target){
       self->guarded.store(id,std::memory_order_release);
       awaitId(self->finished,id,"D_GUARD_TIMEOUT");
     }else{
       awaitId(self->guarded,id,"D_BARRIER_TIMEOUT");
       if(xTaskNotify(self->actor,id,eSetValueWithoutOverwrite)!=pdPASS)stopInvalid("D_WAKE");
       // Loop back into waitId and block so the worker can run here.
     }
   }
 }
 static void task(void*){
   unsigned lastId=0;
   uint32_t state=0;
   for(;;){
     unsigned id=waitId();
     int64_t enter=esp_timer_get_time();
     unsigned c=xPortGetCoreID();
     if(xTaskGetCurrentTaskHandle()!=self->actor || id!=lastId+1)stopInvalid("D_ID");
     lastId=id;
     if(id&1)state=mig.seeds[((id-1)/2)%16];
     state=mig.runFixedWork(64,state);
     unsigned endCore=xPortGetCoreID();
     Trace r{id,c,endCore,state,enter,esp_timer_get_time()};
     self->finished.store(id,std::memory_order_release);
     if(xQueueSend(self->results,&r,0)!=pdPASS)stopInvalid("D_SEND");
   }
 }
 void init(){
   self=this;results=xQueueCreate(1,sizeof(Trace));
   if(!results || xTaskCreatePinnedToCore(task,"Dworker",4096,nullptr,6,&actor,tskNO_AFFINITY)!=pdPASS)stopInvalid("D_CREATE");
   for(unsigned c=0;c<2;c++)
     if(xTaskCreatePinnedToCore(dispatch,c?"Dw1":"Dw0",3072,(void*)(uintptr_t)c,7,&waker[c],c)!=pdPASS)stopInvalid("D_DISPATCH");
   vTaskDelay(2);
 }
 Trace fire(unsigned c){
   int64_t t0=esp_timer_get_time();
   while(eTaskGetState(actor)!=eBlocked){
     if(esp_timer_get_time()-t0>5000)stopInvalid("D_NOT_BLOCKED");
   }
   unsigned id=++serialId;
   // Release remote helper first. CPU1 helper preempts this controller.
   unsigned token=(id<<1)|c;
   if(xTaskNotify(waker[0],token,eSetValueWithoutOverwrite)!=pdPASS ||
      xTaskNotify(waker[1],token,eSetValueWithoutOverwrite)!=pdPASS)stopInvalid("D_REQUEST");
   Trace r{};
   if(xQueueReceive(results,&r,pdMS_TO_TICKS(100))!=pdPASS||r.id!=id||r.beginCore>1||r.endCore>1)stopInvalid("D_RESULT");
   return r;
 }
 void batch(unsigned cross,Stats &s){
   for(unsigned i=0;i<64;i++){
     // 0,1,1,0 repeated, giving equal between-job switch counts per cyclic batch.
     unsigned src=(i^(i>>1))&1,dst=src^cross;
     Trace a=fire(src),b=fire(dst);
     if(b.value!=mig.expectedChecksums[i%16]||b.enter<a.leave||b.leave<b.enter)stopInvalid("D_WORK");
     if(previous<2){s.links++;s.boundary+=previous!=a.beginCore;}
     previous=b.endCore;
     s.wrong+=a.beginCore!=src||b.beginCore!=dst;
     s.intra+=a.beginCore!=a.endCore||b.beginCore!=b.endCore;
     s.route[2*a.endCore+b.beginCore]++;
     s.gap+=b.enter-a.leave;
     s.finish+=b.leave-a.leave;
   }
 }
};
RealMove *RealMove::self=nullptr;
RealMove realMove;

struct Experiment {
 Preferences nv;
 struct Times {
   RealMove::Stats d[10][2];
   unsigned a[10][2][2][2]; // pair, treatment, source, sum(start/finish) us
   unsigned b[10][2]; // sum of 128 events, us
   unsigned c[50][2]; // sum of 2000 decisions, us
 } t{};
 struct Row {
   RealMove::Stats d;
   unsigned mode,offset,begin,end,duration,n,late,midLate,maxWork,maxLag;
 } row{};
 const char* label(unsigned m){
   const char* names[]={"SAME","CROSS","BASE","PREEMPT","CACHE","AB","D_STAY","D_MOVE"};
   return names[m];
 }
 unsigned modeFor(unsigned i){return (i%8)^((i/8)%2);}
 void key(char *s,unsigned i){s[0]='s';s[1]='0'+i/10;s[2]='0'+i%10;s[3]=0;}
 void printD(unsigned i,unsigned m,const RealMove::Stats &d){
   Serial.printf("D,%u,%s,%u,%u,%u,%u,%u,%u,%u,%u,%llu,%llu\n",i,label(m),d.route[0],d.route[1],d.route[2],d.route[3],d.wrong,d.intra,d.boundary,d.links,(unsigned long long)d.gap,(unsigned long long)d.finish);
 }
 void dump(){
   if(!nv.begin("hv3e2p22",true)){Serial.println("NO_LOG");return;}
   char reason[64]={};
   if(nv.getBytesLength("error")>1 && nv.getBytes("error",reason,sizeof reason) && reason[0])Serial.printf("E2_FAIL,%s\n",reason);
   if(nv.getUInt("probe",0)){Serial.println("PROBE_ONLY,NO_MEASUREMENT");nv.end();return;}
   if(nv.getUInt("fmt",0)!=2){Serial.println("NO_P22_LOG");nv.end();return;}
   unsigned count=nv.getUInt("count",0);
   Serial.printf("E2_P22,first=1,saved=%u/22,step=%u\n",count,nv.getUInt("step",999));
   Serial.println("D,energy_seq,mode,n00,n01,n10,n11,wrong_target,intra_changes,between_changes,links,gap_sum_us,finish_sum_us");
   Serial.println("E,seq,round,mode,wake_to_start_us,mid_begin_us,mid_end_us,duration_us,mid_events,misses,mid_misses,max_work_us,max_start_lag_us");
   for(unsigned i=0;i<count && i<22;i++){
     if(!readRow(i) || row.mode!=modeFor(i)){Serial.println("INVALID_ROW");break;}
     Serial.printf("E,%u,%u,%s,%u,%u,%u,%u,%u,%u,%u,%u,%u\n",i+1,i/8+1,label(row.mode),row.offset,row.begin,row.end,row.duration,row.n,row.late,row.midLate,row.maxWork,row.maxLag);
     if(row.mode>=6)printD(i+1,row.mode,row.d);
   }
   nv.end();Serial.println("END_LOG");Serial.flush();
 }
 void setStep(unsigned v){if(!nv.putUInt("step",v))stopInvalid("NVS_STEP");}
 void check(){
   if(xPortGetCoreID()!=1 || ESP.getCpuFreqMHz()!=240 || !digitalRead(busyPin))stopInvalid("CORE_FREQ_RADIO");
 }
 void configure(unsigned m){
   if(m==2||m==3)pre.configureMode(m==3?Pre::Mode::Preempt:Pre::Mode::Base);
 }
 void period(unsigned m, bool central=false){
   if(m<2)mig.runBatch(m?Mig::Mode::Cross:Mig::Mode::Same,nullptr);
   else if(m<4)pre.runBatch(m==3?Pre::Mode::Preempt:Pre::Mode::Base,nullptr);
   else if(m>=6){RealMove::Stats discard{};realMove.batch(m-6,central?row.d:discard);}
   else if(!decAB.replayPeriod(m==5?Decision::selectAB:Decision::readCached))stopInvalid("AB_BATCH");
 }
 void timing(){
   check();
   if(!decAB.prepareSnapshots() || decAB.inputChecksum!=0x3B81A369u ||
      decAB.expectedChecksum!=0x13B5BB45u)stopInvalid("SNAPSHOTS");
   mig.measureTiming();pre.measureTiming();decAB.measurePairs();
   if(decAB.runError || decAB.completedPairs!=50)stopInvalid("DECISION_TIME");
   for(unsigned i=0;i<10;i++)for(unsigned j=0;j<2;j++){
     auto &a=j?mig.pairs[i].cross:mig.pairs[i].same;
     for(unsigned k=0;k<2;k++){
       auto &r=a.route[k];
       if(r.count!=64)stopInvalid("ROUTE_COUNT");
       t.a[i][j][k][0]=r.startSumUs;t.a[i][j][k][1]=r.finishSumUs;
     }
     auto &b=j?pre.pairs[i].preempt:pre.pairs[i].base;
     if(b.count!=128 || b.preemptions!=128*j)stopInvalid("PRE_COUNT");
     t.b[i][j]=b.totalSumUs;
   }
   for(unsigned i=0;i<50;i++){
     t.c[i][0]=decAB.pairs[i].baseline.durationUs;t.c[i][1]=decAB.pairs[i].ab.durationUs;
   }
   for(unsigned i=0;i<10;i++)for(unsigned h=0;h<2;h++){
     unsigned j=h^(i&1);
     vTaskDelay(2);realMove.previous=2;
     realMove.batch(j,t.d[i][j]);
   }
   for(unsigned i=0;i<10;i++)for(unsigned j=0;j<2;j++){
     const auto &d=t.d[i][j];
     if(d.wrong||d.intra||d.route[j]!=32||d.route[3-j]!=32)stopInvalid("D_TIMING_ROUTE");
   }
   // Keep original paired timing data in the archived UART log. No second timing blob.
   for(unsigned m=0;m<8;m++){
     configure(m);
     for(unsigned k=0;k<10;k++){
       vTaskDelay(5);
       int64_t start=esp_timer_get_time();period(m);
       if(esp_timer_get_time()-start>=20000)stopInvalid("PREFLIGHT_20MS");
     }
   }
 }
 void stage(unsigned i){
   setStep(101+i);
   row=Row{};unsigned m=modeFor(i);row.mode=m;configure(m);
   flashStage(m+1);Serial.flush();
   if(esp_sleep_enable_timer_wakeup(1500000ULL)!=ESP_OK || esp_light_sleep_start()!=ESP_OK)stopInvalid("MARK");
   int64_t wake=esp_timer_get_time();
   if(esp_sleep_get_wakeup_cause()!=ESP_SLEEP_WAKEUP_TIMER)stopInvalid("WAKE");
   delay(2000);check();vTaskDelay(1);
   TickType_t tick=xTaskGetTickCount();
   int64_t t0=esp_timer_get_time();row.offset=t0-wake;
   for(unsigned k=0;k<4500;k++){
     int64_t now=esp_timer_get_time();
     if(k==750)row.begin=now-t0;
     if(k==3750)row.end=now-t0;
     int64_t lag=now-t0-20000LL*k;
     if(lag>row.maxLag)row.maxLag=lag;
     period(m,k>=750 && k<3750);
     int64_t finish=esp_timer_get_time();
     unsigned cost=finish-now;
     if(cost>row.maxWork)row.maxWork=cost;
     bool mid=k>=750 && k<3750;
     if(mid)row.n+=m<4?128:(m<6?20000:64);
     if(cost>=20000 || finish-t0>=20000LL*(k+1)){
       row.late++;if(mid)row.midLate++;
       if(row.late>=10)stopInvalid("REPEATED_OVERRUN");
     }
     vTaskDelayUntil(&tick,pdMS_TO_TICKS(20));
   }
   row.duration=esp_timer_get_time()-t0;check();
   saveRow(i);
   if(m>=6 && (row.d.wrong||row.d.intra||row.d.route[m-6]!=96000||row.d.route[9-m]!=96000))stopInvalid("D_STAGE_ROUTE");
 }
 // Four 40-byte E records per key. Only D stages need their extra fields.
 struct Block {unsigned e[4][10];} block{},verify{};
 static_assert(sizeof(unsigned)==4 && sizeof(Block)==160,"Record size");
 void storeChecked(const char *k,const void *p,size_t n){
   for(unsigned attempt=0;attempt<3;attempt++){
     if(n<=sizeof verify && nv.putBytes(k,p,n)==n && nv.getBytes(k,&verify,n)==n &&
        memcmp(p,&verify,n)==0)return;
     delay(30);
   }
   Serial.printf("WRITE_FAIL,key=%s,bytes=%u\n",k,(unsigned)n);
   stopInvalid("SLOT_WRITE_VERIFY");
 }
 void saveRow(unsigned i){
   if(i%4==0)block=Block{};
   unsigned v[]={row.mode,row.offset,row.begin,row.end,row.duration,row.n,
                 row.late,row.midLate,row.maxWork,row.maxLag};
   memcpy(block.e[i%4],v,sizeof v);
   char k[4];key(k,i/4);k[0]='b';
   storeChecked(k,&block,sizeof block);
   if(row.mode>=6){key(k,i);k[0]='d';storeChecked(k,&row.d,sizeof row.d);}
   if(!nv.putUInt("count",i+1))stopInvalid("COUNT_SAVE");
 }
 bool readRow(unsigned i){
   char k[4];key(k,i/4);k[0]='b';
   if(nv.getBytes(k,&verify,sizeof verify)!=sizeof verify)return false;
   const unsigned *v=verify.e[i%4];row=Row{};
   row.mode=v[0];row.offset=v[1];row.begin=v[2];row.end=v[3];row.duration=v[4];
   row.n=v[5];row.late=v[6];row.midLate=v[7];row.maxWork=v[8];row.maxLag=v[9];
   if(row.mode<6)return true;
   key(k,i);k[0]='d';return nv.getBytes(k,&row.d,sizeof row.d)==sizeof row.d;
 }
 bool startStore(bool test){
   if(!nv.begin("hv3e2p22",false))stopInvalid("NVS_OPEN");
   if(test && nv.getUInt("count",0)>0 && nv.getUInt("probe",0)!=1){
     Serial.println("STORE_TEST,BLOCKED,existing rows; send L");nv.end();return false;
   }
   if(!nv.clear())stopInvalid("NVS_CLEAR");
   if(!nv.putUInt("probe",test?1:0)||!nv.putUInt("count",0)||
      !nv.putUInt("step",1)||!nv.putUInt("fmt",2))stopInvalid("NVS_HEADER");
   char blank[64]={};
   storeChecked("error",blank,sizeof blank);
   errorStore=&nv;
   if(test){
     for(unsigned i=0;i<22;i++){
       setStep(101+i);row=Row{};row.mode=modeFor(i);row.offset=2000000+i;
       row.d.gap=123456+i;saveRow(i);
     }
     for(unsigned i=0;i<22;i++){
       if(!readRow(i)||row.mode!=modeFor(i)||row.offset!=2000000+i||
          (row.mode>=6 && row.d.gap!=123456+i))stopInvalid("PROBE_READ");
     }
     errorStore=nullptr;
     if(!nv.clear())stopInvalid("PROBE_CLEAR");
     nv.end();Serial.println("STORE_TEST,PASS,22/22");Serial.flush();
   }
   return true;
 }
 void run(){
   pinMode(LED_BUILTIN,OUTPUT);digitalWrite(LED_BUILTIN,LOW);
   pinMode(0,INPUT_PULLUP);Serial.begin(115200);
   if(!setCpuFrequencyMhz(240)||ESP.getCpuFreqMHz()!=240)stopInvalid("CPU");
   Serial.println("READY,HV3E2P22B,S storage test, L log, T workload test, PRG start");
   for(;;){
     if(Serial.available()){
       int ch=Serial.read();
       if(ch=='L')dump();
       if(ch=='S')startStore(true);
       if(ch=='T'){
         Serial.println("TEST_ONLY,HV3E2P22B,reset after test");Serial.flush();
         mig.init();pre.init();realMove.init();vTaskPrioritySet(nullptr,3);
         if(!decAB.prepareSnapshots()||decAB.inputChecksum!=0x3B81A369u||decAB.expectedChecksum!=0x13B5BB45u)stopInvalid("SNAPSHOTS");
         bool routeOK=true;
         Serial.println("D,test,mode,n00,n01,n10,n11,wrong_target,intra_changes,between_changes,links,gap_sum_us,finish_sum_us");
         for(unsigned m=0;m<8;m++){
           configure(m);row=Row{};unsigned peak=0;realMove.previous=2;
           for(unsigned k=0;k<20;k++){
             vTaskDelay(5);int64_t start=esp_timer_get_time();period(m,true);
             unsigned elapsed=esp_timer_get_time()-start;if(elapsed>peak)peak=elapsed;
           }
           Serial.printf("TEST,%s,max_us=%u\n",label(m),peak);
           if(m>=6){
             printD(0,m,row.d);
             unsigned j=m-6;
             if(row.d.wrong||row.d.intra||row.d.route[j]!=640||row.d.route[3-j]!=640)routeOK=false;
           }
           if(peak>=20000)stopInvalid("TEST_OVERRUN");
         }
         Serial.println(routeOK?"TEST_END,PASS":"TEST_END,CHECK_D");Serial.flush();
         for(;;)delay(1000);
       }
     }
     if(!digitalRead(0)){delay(35);if(!digitalRead(0)){waitButton(HIGH);break;}}
     delay(10);
   }
   // Explicit PRG start replaces this experiment's old records only.
   startStore(false);
   if(gpio_set_level(GPIO_NUM_36,1)!=ESP_OK || gpio_set_direction(GPIO_NUM_36,GPIO_MODE_OUTPUT)!=ESP_OK)stopInvalid("VEXT");
   delay(100);configureRadio(true);
   if(gpio_hold_en(GPIO_NUM_8)!=ESP_OK||gpio_hold_en(GPIO_NUM_12)!=ESP_OK||gpio_hold_en(GPIO_NUM_36)!=ESP_OK)stopInvalid("HOLD");
   mig.init();pre.init();realMove.init();vTaskPrioritySet(nullptr,3);setStep(2);timing();
   for(unsigned i=0;i<22;i++)stage(i);
   setStep(0);errorStore=nullptr;nv.end();vTaskPrioritySet(nullptr,1);Serial.println("DONE,send L after reset");
 }
};
Experiment expTwo;
