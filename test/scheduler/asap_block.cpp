#include <algorithm>
#include <functional>
#include <memory>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include <gtest/gtest.h>

#include <metasim/simul.hpp>

#include <rtsim/cpu.hpp>
#include <rtsim/json_trace.hpp>
#include <rtsim/mrtkernel.hpp>
#include <rtsim/scheduler/gpfp_asap_block_scheduler.hpp>
#include <rtsim/task.hpp>

namespace RTSim {

class FakeASAPBlockTask : public AbsRTTask {
private:
    int _task_number;
    Tick _period;
    Tick _arrival;
    bool _active;
    bool _executing;
    AbsKernel *_kernel;

public:
    FakeASAPBlockTask(int task_number, int period, int arrival = 0)
        : _task_number(task_number),
          _period(period),
          _arrival(arrival),
          _active(true),
          _executing(false),
          _kernel(nullptr) {}

    void schedule() override { _executing = true; }
    void deschedule() override { _executing = false; }
    void activate() override { _active = true; }
    bool isActive() const override { return _active; }
    bool isExecuting() const override { return _executing; }
    Tick getArrival() const override { return _arrival; }
    Tick getLastArrival() const override { return _arrival; }
    void setKernel(AbsKernel *kernel) override { _kernel = kernel; }
    AbsKernel *getKernel() override { return _kernel; }
    void refreshExec(double, double) override {}
    double getMaxExecutionCycles() const override { return 1.0; }
    Tick getDeadline() const override { return _arrival + _period; }
    Tick getRelDline() const override { return _period; }
    Tick getPeriod() const override { return _period; }
    int getTaskNumber() const override { return _task_number; }
    double getWCET(double = 1.0) const override { return 1.0; }
    double getRemainingWCET(double = 1.0) const override { return 1.0; }
    std::string toString() const override {
        return "FakeASAPBlockTask" + std::to_string(_task_number);
    }

    void setExecuting(bool executing) { _executing = executing; }
    void setActive(bool active) { _active = active; }
};

class DispatchTestTask : public Task {
private:
    Tick _period;
    int _schedule_count;

public:
    DispatchTestTask(int period,
                     const std::string &name,
                     int relative_deadline = -1,
                     int max_execution = 1)
        : Task(nullptr,
               Tick(relative_deadline >= 0 ? relative_deadline : period),
               Tick(0),
               name,
               1000,
               Tick(max_execution)),
          _period(period),
          _schedule_count(0) {
        insertCode("fixed(1,control);");
    }

    Tick getPeriod() const override { return _period; }

    void schedule() override {
        state = TSK_EXEC;
        ++_schedule_count;
    }

    void deschedule() override {
        state = TSK_READY;
    }

    void releaseAt(Tick tick) {
        arrival = tick;
        lastArrival = tick;
        state = TSK_READY;
    }

    int getScheduleCount() const { return _schedule_count; }
};

class RemainingTimeReadCountingTask : public DispatchTestTask {
public:
    using DispatchTestTask::DispatchTestTask;

    double getRemainingWCET(double capacity = 1.0) const override {
        ++remaining_time_reads;
        return DispatchTestTask::getRemainingWCET(capacity);
    }

    mutable int remaining_time_reads = 0;
};

class TestActionEvent : public MetaSim::Event {
private:
    std::function<void()> _action;

public:
    explicit TestActionEvent(std::function<void()> action)
        : MetaSim::Event("ASAPBlockTestAction"),
          _action(std::move(action)) {}

    void doit() override {
        _action();
    }
};

class ASAPBlockSchedulerTestPeer {
public:
    static void addTaskModel(ASAPBlockScheduler &scheduler,
                             AbsRTTask *task,
                             int period,
                             double unit_energy) {
        auto *model =
            new ASAPBlockTaskModel(task, period, 1, "test");
        model->_unit_energy = unit_energy;
        model->_total_energy = unit_energy;
        model->setActive();
        scheduler._task_models[task] = model;
    }

    static void sort(ASAPBlockScheduler &scheduler,
                     std::vector<AbsRTTask *> &tasks) {
        scheduler.sortByRMPriority(tasks);
    }

    static std::vector<AbsRTTask *> select(
        ASAPBlockScheduler &scheduler,
        const std::vector<AbsRTTask *> &tasks,
        std::size_t processors,
        double available_energy,
        double &reserved_energy,
        bool &stopped_by_energy) {
        return scheduler.selectASAPBlockPrefix(tasks,
                                               processors,
                                               available_energy,
                                               reserved_energy,
                                               stopped_by_energy);
    }

    static void commit(ASAPBlockScheduler &scheduler,
                       Tick tick,
                       double available_energy) {
        scheduler.commitTickEnergy(tick, available_energy);
    }

    static void arrive(ASAPBlockScheduler &scheduler,
                       AbsRTTask *task) {
        scheduler.onTaskArrival(task);
    }

    static std::vector<AbsRTTask *> collect(
        ASAPBlockScheduler &scheduler,
        Tick tick) {
        return scheduler.collectActiveJobs(tick);
    }

    static void freeze(ASAPBlockScheduler &scheduler,
                       Tick tick,
                       std::vector<AbsRTTask *> selected,
                       double reserved_energy,
                       bool stopped_by_energy) {
        scheduler.freezeTickSelection(tick,
                                      std::move(selected),
                                      reserved_energy,
                                      stopped_by_energy);
    }

    static void suspendUnselected(
        ASAPBlockScheduler &scheduler,
        const std::vector<AbsRTTask *> &active_jobs) {
        scheduler.suspendUnselectedRunningJobs(active_jobs);
    }

    static void cancelAutomaticTick(
        ASAPBlockScheduler &scheduler) {
        scheduler._tick_event->drop();
        scheduler._first_tick_scheduled = false;
    }

    static bool acceptsDispatchCompletion(
        const ASAPBlockScheduler &scheduler,
        AbsRTTask *task) {
        return scheduler.acceptsDispatchCompletion(task);
    }
};

TEST(ASAPBlockScheduler, SortsByPeriodThenTaskNumber) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask task3(3, 10);
    FakeASAPBlockTask task1(1, 10);
    FakeASAPBlockTask task2(2, 5);

    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task3, 10, 1.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task1, 10, 1.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task2, 5, 1.0);

    std::vector<AbsRTTask *> tasks{&task3, &task1, &task2};
    ASAPBlockSchedulerTestPeer::sort(scheduler, tasks);

    EXPECT_EQ(tasks,
              (std::vector<AbsRTTask *>{&task2, &task1, &task3}));
}

TEST(ASAPBlockScheduler, EnergyWallPreventsLowerPriorityBypass) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask task1(1, 5);
    FakeASAPBlockTask task2(2, 10);
    FakeASAPBlockTask task3(3, 20);

    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task1, 5, 2.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task2, 10, 5.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &task3, 20, 0.5);

    std::vector<AbsRTTask *> tasks{&task1, &task2, &task3};
    double reserved = 0.0;
    bool stopped = false;
    auto selected = ASAPBlockSchedulerTestPeer::select(
        scheduler, tasks, 3, 3.0, reserved, stopped);

    EXPECT_EQ(selected, (std::vector<AbsRTTask *>{&task1}));
    EXPECT_DOUBLE_EQ(reserved, 2.0);
    EXPECT_TRUE(stopped);
}

TEST(ASAPBlockScheduler, UsesAbsoluteDeadlineWhenDNotEqualT) {
    auto &simulation = MetaSim::Simulation::getInstance();
    ASAPBlockScheduler scheduler;
    CPU cpu("asap-block-absolute-deadline-cpu", nullptr);
    MRTKernel kernel(&scheduler, std::set<CPU *>{&cpu});
    DispatchTestTask task(100, "asap-block-deadline-task", 10, 20);

    kernel.addTask(task, "period=100,wcet=20,workload=control");

    simulation.initSingleRun();
    ASAPBlockSchedulerTestPeer::cancelAutomaticTick(scheduler);
    task.activate(Tick(3));

    simulation.run_to(Tick(3));
    EXPECT_EQ(task.getArrival(), Tick(3));
    EXPECT_EQ(task.getRelDline(), Tick(10));
    EXPECT_EQ(task.getDeadline(), Tick(13));
    EXPECT_TRUE(task.isActive());

    simulation.run_to(Tick(12));
    EXPECT_TRUE(task.isActive());

    simulation.run_to(Tick(13));
    EXPECT_FALSE(task.isActive());
    const auto active = ASAPBlockSchedulerTestPeer::collect(
        scheduler, Tick(13));
    EXPECT_EQ(std::find(active.begin(), active.end(), &task), active.end());

    simulation.endSingleRun();
}

TEST(ASAPBlockScheduler, UnaffordableHighestPrioritySelectsNothing) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask high(1, 5);
    FakeASAPBlockTask low(2, 10);

    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &high, 5, 2.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &low, 10, 0.5);

    std::vector<AbsRTTask *> tasks{&high, &low};
    double reserved = 0.0;
    bool stopped = false;
    auto selected = ASAPBlockSchedulerTestPeer::select(
        scheduler, tasks, 2, 1.5, reserved, stopped);

    EXPECT_TRUE(selected.empty());
    EXPECT_DOUBLE_EQ(reserved, 0.0);
    EXPECT_TRUE(stopped);
}

TEST(ASAPBlockScheduler, EnergyBlockedJobRemainsEligibleNextTick) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask high(1, 5);
    ASAPBlockSchedulerTestPeer::addTaskModel(
        scheduler, &high, 5, 2.0);

    std::vector<AbsRTTask *> tasks{&high};
    double reserved = 0.0;
    bool stopped = false;
    auto first_tick = ASAPBlockSchedulerTestPeer::select(
        scheduler, tasks, 1, 1.5, reserved, stopped);

    EXPECT_TRUE(first_tick.empty());
    EXPECT_TRUE(high.isActive());

    auto next_tick = ASAPBlockSchedulerTestPeer::select(
        scheduler, tasks, 1, 2.0, reserved, stopped);

    EXPECT_EQ(next_tick,
              (std::vector<AbsRTTask *>{&high}));
    EXPECT_TRUE(high.isActive());
}

TEST(ASAPBlockScheduler, RunningJobDoesNotDependOnIsActiveFlag) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask running(1, 5);
    ASAPBlockSchedulerTestPeer::addTaskModel(
        scheduler, &running, 5, 1.0);
    ASAPBlockSchedulerTestPeer::arrive(scheduler, &running);
    running.setActive(false);
    running.setExecuting(true);

    auto active = ASAPBlockSchedulerTestPeer::collect(
        scheduler, MetaSim::Simulation::getInstance().getTime());

    EXPECT_EQ(active,
              (std::vector<AbsRTTask *>{&running}));
}

TEST(ASAPBlockScheduler, PreservesResidualAndRejectsDuplicateCommit) {
    ASAPBlockScheduler scheduler;

    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, Tick(0), {}, 0.0, false);
    ASAPBlockSchedulerTestPeer::commit(
        scheduler, Tick(0), 1.5);

    EXPECT_DOUBLE_EQ(scheduler.getCurrentEnergy(), 1.5);
    EXPECT_DOUBLE_EQ(scheduler.getTotalEnergyConsumed(), 0.0);

    FakeASAPBlockTask task(1, 5);
    ASAPBlockSchedulerTestPeer::freeze(
        scheduler,
        MetaSim::Simulation::getInstance().getTime(),
        {&task},
        0.0,
        false);
    EXPECT_EQ(scheduler.getTaskN(0), &task);
    EXPECT_EQ(scheduler.getTaskN(0), &task);
    EXPECT_DOUBLE_EQ(scheduler.getCurrentEnergy(), 1.5);
    EXPECT_DOUBLE_EQ(scheduler.getTotalEnergyConsumed(), 0.0);

    EXPECT_THROW(
        ASAPBlockSchedulerTestPeer::commit(
            scheduler, Tick(0), 1.5),
        std::logic_error);

    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, Tick(1), {&task}, 2.0, false);
    ASAPBlockSchedulerTestPeer::commit(
        scheduler, Tick(1), 2.5);
    EXPECT_DOUBLE_EQ(scheduler.getCurrentEnergy(), 0.5);
    EXPECT_DOUBLE_EQ(scheduler.getTotalEnergyConsumed(), 2.0);
}

TEST(ASAPBlockScheduler, GetTaskNOnlyReadsFrozenCurrentTickPrefix) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask task(1, 5);

    EXPECT_EQ(scheduler.getTaskN(0), nullptr);

    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, MetaSim::SIMUL.getTime(), {&task}, 1.0, false);

    EXPECT_EQ(scheduler.getTaskN(0), &task);
    EXPECT_EQ(scheduler.getTaskN(1), nullptr);
}

TEST(ASAPBlockScheduler, CurrentTickReleaseDisplacesLowerPriorityJob) {
    ASAPBlockScheduler scheduler;
    FakeASAPBlockTask low(2, 20);
    FakeASAPBlockTask high(1, 5);
    low.setExecuting(true);

    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &low, 20, 1.0);
    ASAPBlockSchedulerTestPeer::addTaskModel(scheduler, &high, 5, 1.0);
    ASAPBlockSchedulerTestPeer::arrive(scheduler, &low);
    ASAPBlockSchedulerTestPeer::arrive(scheduler, &high);

    auto active = ASAPBlockSchedulerTestPeer::collect(
        scheduler, MetaSim::Simulation::getInstance().getTime());
    ASAPBlockSchedulerTestPeer::sort(scheduler, active);

    double reserved = 0.0;
    bool stopped = false;
    auto selected = ASAPBlockSchedulerTestPeer::select(
        scheduler, active, 1, 1.0, reserved, stopped);

    ASSERT_EQ(selected.size(), 1U);
    EXPECT_EQ(selected.front(), &high);
    EXPECT_EQ(std::find(selected.begin(), selected.end(), &low),
              selected.end());
}

TEST(ASAPBlockScheduler, DescheduleTraceReusesEvaluatedCandidates) {
    auto &simulation = MetaSim::Simulation::getInstance();
    JSONTrace trace("/tmp/partsim_asap_block_deschedule_trace_candidates.json");
    ASAPBlockScheduler scheduler;
    scheduler.setTraceLogger(&trace);
    CPU cpu("asap-block-deschedule-trace-cpu", nullptr);
    MRTKernel kernel(&scheduler, std::set<CPU *>{&cpu});
    RemainingTimeReadCountingTask low(20, "asap-block-deschedule-trace-low");
    DispatchTestTask high(5, "asap-block-deschedule-trace-high");
    kernel.addTask(low, "period=20,wcet=1,workload=control");
    kernel.addTask(high, "period=5,wcet=1,workload=control");

    simulation.initSingleRun();
    ASAPBlockSchedulerTestPeer::cancelAutomaticTick(scheduler);
    low.releaseAt(Tick(0));
    kernel.onArrival(&low);
    ASAPBlockSchedulerTestPeer::freeze(scheduler, Tick(0), {&low}, 0.0, false);
    kernel.dispatch();
    simulation.run_to(Tick(0));
    EXPECT_EQ(kernel.getTask(&cpu), &low);

    TestActionEvent preempt([&]() {
        const Tick tick = simulation.getTime();
        high.releaseAt(tick);
        kernel.onArrival(&high);
        const auto active = ASAPBlockSchedulerTestPeer::collect(scheduler, tick);
        EXPECT_NE(std::find(active.begin(), active.end(), &low), active.end());
        ASAPBlockSchedulerTestPeer::freeze(scheduler, tick, {&high}, 0.0, false);

        const int reads_before_suspend = low.remaining_time_reads;
        ASAPBlockSchedulerTestPeer::suspendUnselected(scheduler, active);
        EXPECT_EQ(low.remaining_time_reads, reads_before_suspend);
    });
    preempt.post(Tick(1));
    simulation.run_to(Tick(1));

    EXPECT_EQ(kernel.getTask(&cpu), &high);
    EXPECT_FALSE(low.isExecuting());
    simulation.endSingleRun();
}

TEST(ASAPBlockScheduler, NoSameTickBackfillAfterCompletion) {
    auto &simulation = MetaSim::Simulation::getInstance();
    ASAPBlockScheduler scheduler;
    CPU cpu("asap-block-no-backfill-cpu", nullptr);
    MRTKernel kernel(&scheduler, std::set<CPU *>{&cpu});
    DispatchTestTask first(5, "asap-block-first");
    DispatchTestTask second(10, "asap-block-second");

    kernel.addTask(first, "period=5,wcet=1,workload=control");
    kernel.addTask(second, "period=10,wcet=1,workload=control");

    simulation.initSingleRun();
    ASAPBlockSchedulerTestPeer::cancelAutomaticTick(scheduler);
    first.releaseAt(Tick(0));
    second.releaseAt(Tick(0));
    kernel.onArrival(&first);
    kernel.onArrival(&second);
    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, Tick(0), {&first}, 0.0, false);
    kernel.dispatch();
    simulation.run_to(Tick(0));

    ASSERT_EQ(first.getScheduleCount(), 1);
    ASSERT_EQ(kernel.getTask(&cpu), &first);

    kernel.onEnd(&first);

    EXPECT_EQ(kernel.getTask(&cpu), nullptr);
    EXPECT_EQ(second.getScheduleCount(), 0);
    EXPECT_EQ(scheduler.getTaskN(0), nullptr);

    TestActionEvent next_tick([&]() {
        ASAPBlockSchedulerTestPeer::freeze(
            scheduler, Tick(1), {&second}, 0.0, false);
        kernel.dispatch();
    });
    next_tick.post(Tick(1));
    simulation.run_to(Tick(1));

    EXPECT_EQ(second.getScheduleCount(), 1);
    EXPECT_EQ(kernel.getTask(&cpu), &second);

    simulation.endSingleRun();
}

TEST(ASAPBlockScheduler, MultiCorePrefixFrozen) {
    auto &simulation = MetaSim::Simulation::getInstance();
    ASAPBlockScheduler scheduler;
    CPU cpu0("asap-block-prefix-cpu0", nullptr);
    CPU cpu1("asap-block-prefix-cpu1", nullptr);
    MRTKernel kernel(&scheduler, std::set<CPU *>{&cpu0, &cpu1});
    DispatchTestTask first(5, "asap-block-prefix-first");
    DispatchTestTask second(10, "asap-block-prefix-second");
    DispatchTestTask third(20, "asap-block-prefix-third");

    kernel.addTask(first, "period=5,wcet=1,workload=control");
    kernel.addTask(second, "period=10,wcet=1,workload=control");
    kernel.addTask(third, "period=20,wcet=1,workload=control");

    simulation.initSingleRun();
    ASAPBlockSchedulerTestPeer::cancelAutomaticTick(scheduler);
    first.releaseAt(Tick(0));
    second.releaseAt(Tick(0));
    third.releaseAt(Tick(0));
    kernel.onArrival(&first);
    kernel.onArrival(&second);
    kernel.onArrival(&third);
    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, Tick(0), {&first, &second}, 0.0, false);
    kernel.dispatch();
    simulation.run_to(Tick(0));

    EXPECT_EQ(first.getScheduleCount(), 1);
    EXPECT_EQ(second.getScheduleCount(), 1);
    EXPECT_EQ(third.getScheduleCount(), 0);
    ASSERT_NE(kernel.getProcessor(&first), nullptr);
    ASSERT_NE(kernel.getProcessor(&second), nullptr);
    EXPECT_NE(kernel.getProcessor(&first), kernel.getProcessor(&second));
    EXPECT_EQ(kernel.getProcessor(&third), nullptr);
    EXPECT_EQ(scheduler.getTaskN(0), &first);
    EXPECT_EQ(scheduler.getTaskN(1), &second);
    EXPECT_EQ(scheduler.getTaskN(2), nullptr);

    simulation.endSingleRun();
}

TEST(ASAPBlockScheduler,
     RejectsStaleDispatchCompletionAfterSelectionChanges) {
    auto &simulation = MetaSim::Simulation::getInstance();
    ASAPBlockScheduler scheduler;
    CPU cpu("asap-block-test-cpu", nullptr);
    MRTKernel kernel(&scheduler, std::set<CPU *>{&cpu});
    DispatchTestTask low(20, "asap-block-low");
    DispatchTestTask high(5, "asap-block-high");

    kernel.setContextSwitchDelay(Tick(1));
    kernel.addTask(low, "period=20,wcet=1,workload=control");
    kernel.addTask(high, "period=5,wcet=1,workload=control");

    simulation.initSingleRun();
    ASAPBlockSchedulerTestPeer::cancelAutomaticTick(scheduler);

    low.releaseAt(Tick(0));
    kernel.onArrival(&low);
    ASAPBlockSchedulerTestPeer::freeze(
        scheduler, Tick(0), {&low}, 0.0, false);
    kernel.dispatch();

    TestActionEvent release_high([&]() {
        high.releaseAt(Tick(1));
        kernel.onArrival(&high);
        ASAPBlockSchedulerTestPeer::freeze(
            scheduler, Tick(1), {&high}, 0.0, false);
    });
    release_high.post(Tick(1));

    TestActionEvent keep_high_selected([&]() {
        ASAPBlockSchedulerTestPeer::freeze(
            scheduler, Tick(2), {&high}, 0.0, false);
    });
    keep_high_selected.post(Tick(2));

    simulation.run_to(Tick(2));

    EXPECT_EQ(low.getScheduleCount(), 0);
    EXPECT_FALSE(low.isExecuting());
    EXPECT_EQ(high.getScheduleCount(), 1);
    EXPECT_TRUE(high.isExecuting());
    EXPECT_EQ(kernel.getTask(&cpu), &high);
    EXPECT_TRUE(ASAPBlockSchedulerTestPeer::acceptsDispatchCompletion(
        scheduler, &high));
    EXPECT_FALSE(ASAPBlockSchedulerTestPeer::acceptsDispatchCompletion(
        scheduler, &low));

    simulation.endSingleRun();
}

} // namespace RTSim
