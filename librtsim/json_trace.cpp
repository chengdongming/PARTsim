#include <rtsim/json_trace.hpp>
#include <algorithm>
#include <iomanip>
#include <cmath>
#include <limits>
#include <sstream>
#include <stdexcept>

namespace RTSim {

    using namespace MetaSim;

    namespace {
        std::vector<AbsRTTask *> validatedB4PriorityUniverse(
            const std::vector<AbsRTTask *> &priority_universe) {
            std::vector<AbsRTTask *> ranked_tasks = priority_universe;
            std::set<AbsRTTask *> unique_universe;
            for (AbsRTTask *task : ranked_tasks) {
                if (!task || !unique_universe.insert(task).second) {
                    throw std::invalid_argument(
                        "decision priority universe must contain unique non-null tasks");
                }
            }
            std::stable_sort(
                ranked_tasks.begin(), ranked_tasks.end(),
                [](AbsRTTask *lhs, AbsRTTask *rhs) {
                    if (lhs->getPeriod() != rhs->getPeriod()) {
                        return lhs->getPeriod() < rhs->getPeriod();
                    }
                    return lhs->getTaskNumber() < rhs->getTaskNumber();
                });
            for (std::size_t i = 0; i < ranked_tasks.size(); ++i) {
                if (i > static_cast<std::size_t>(
                            std::numeric_limits<std::uint32_t>::max())) {
                    throw std::overflow_error(
                        "decision priority rank exceeds uint32 range");
                }
                if (i > 0 &&
                    ranked_tasks[i - 1]->getPeriod() ==
                        ranked_tasks[i]->getPeriod() &&
                    ranked_tasks[i - 1]->getTaskNumber() ==
                        ranked_tasks[i]->getTaskNumber()) {
                    throw std::invalid_argument(
                        "decision priority universe has a duplicate RM key");
                }
            }
            return ranked_tasks;
        }

        std::string b4TaskName(AbsRTTask *task) {
            Task *concrete_task = dynamic_cast<Task *>(task);
            return concrete_task
                ? concrete_task->getName()
                : std::string("task_") +
                    std::to_string(task->getTaskNumber());
        }
    } // namespace

    std::vector<ObservabilityTaskMetadata>
    makeB4ObservabilityTaskMetadata(
        const std::vector<AbsRTTask *> &priority_universe) {
        const std::vector<AbsRTTask *> ranked_tasks =
            validatedB4PriorityUniverse(priority_universe);
        std::vector<ObservabilityTaskMetadata> metadata;
        metadata.reserve(ranked_tasks.size());
        for (std::size_t i = 0; i < ranked_tasks.size(); ++i) {
            Task *concrete_task = dynamic_cast<Task *>(ranked_tasks[i]);
            if (!concrete_task) {
                throw std::invalid_argument(
                    "observability task has no configured deadline surface");
            }
            const std::int64_t relative_deadline = static_cast<std::int64_t>(
                concrete_task->getConfiguredRelDline());
            if (relative_deadline <= 0) {
                throw std::invalid_argument(
                    "observability task relative deadline must be positive");
            }
            metadata.push_back(ObservabilityTaskMetadata{
                b4TaskName(ranked_tasks[i]),
                static_cast<std::uint32_t>(i),
                static_cast<std::uint64_t>(relative_deadline)});
        }
        return metadata;
    }

    DecisionRecord makeOwnedDecisionRecord(
        std::int64_t tick,
        std::size_t processor_count,
        double available_energy_j,
        double energy_epsilon_j,
        const std::vector<AbsRTTask *> &priority_universe,
        const std::vector<AbsRTTask *> &observed_jobs,
        const std::set<AbsRTTask *> &candidates,
        const std::set<AbsRTTask *> &infinite_energy_dispatch_demand,
        const std::set<AbsRTTask *> &actual_dispatch,
        const std::map<AbsRTTask *, double> &incremental_energy_costs_j,
        const std::map<AbsRTTask *, DecisionExclusionReason>
            &exclusion_reasons,
        bool sync_batch_evaluation,
        bool sync_batch_reject,
        bool alap_deferral_opportunity,
        bool positive_slack_deferral,
        bool st_charging_opportunity,
        bool st_slack_charging_wait) {
        const std::vector<AbsRTTask *> ranked_tasks =
            validatedB4PriorityUniverse(priority_universe);

        std::map<AbsRTTask *, std::uint32_t> ranks;
        for (std::size_t i = 0; i < ranked_tasks.size(); ++i) {
            ranks.emplace(ranked_tasks[i], static_cast<std::uint32_t>(i));
        }

        std::set<AbsRTTask *> observed_set;
        for (AbsRTTask *task : observed_jobs) {
            if (!task || !observed_set.insert(task).second ||
                ranks.find(task) == ranks.end()) {
                throw std::invalid_argument(
                    "observed decision jobs must be unique members of the priority universe");
            }
        }
        const auto require_observed_membership =
            [&observed_set](const std::set<AbsRTTask *> &members,
                            const char *name) {
                for (AbsRTTask *task : members) {
                    if (!task || observed_set.find(task) == observed_set.end()) {
                        throw std::invalid_argument(
                            std::string(name) +
                            " must be a subset of observed decision jobs");
                    }
                }
            };
        require_observed_membership(candidates, "candidate set");
        require_observed_membership(
            infinite_energy_dispatch_demand,
            "infinite-energy dispatch demand");
        require_observed_membership(actual_dispatch, "actual dispatch");

        DecisionRecord record;
        record.tick = tick;
        record.processor_count = processor_count;
        record.available_energy_j = available_energy_j;
        record.energy_epsilon_j = energy_epsilon_j;
        record.sync_batch_evaluation = sync_batch_evaluation;
        record.sync_batch_reject = sync_batch_reject;
        record.alap_deferral_opportunity = alap_deferral_opportunity;
        record.positive_slack_deferral = positive_slack_deferral;
        record.st_charging_opportunity = st_charging_opportunity;
        record.st_slack_charging_wait = st_slack_charging_wait;
        record.jobs.reserve(observed_jobs.size());
        for (AbsRTTask *task : observed_jobs) {
            const auto cost_it = incremental_energy_costs_j.find(task);
            const auto reason_it = exclusion_reasons.find(task);
            if (cost_it == incremental_energy_costs_j.end() ||
                reason_it == exclusion_reasons.end()) {
                throw std::invalid_argument(
                    "every observed decision job requires cost and exclusion metadata");
            }

            Task *concrete_task = dynamic_cast<Task *>(task);
            const std::string task_name = b4TaskName(task);
            const std::int64_t release_time = concrete_task
                ? static_cast<std::int64_t>(concrete_task->getLastArrival())
                : static_cast<std::int64_t>(task->getArrival());
            const std::uint32_t rank = ranks.at(task);

            DecisionJobRecord job;
            job.job_id = task_name + "@" + std::to_string(release_time);
            job.task_name = task_name;
            job.priority_rank = rank;
            job.candidate = candidates.find(task) != candidates.end();
            job.infinite_energy_dispatch_demand =
                infinite_energy_dispatch_demand.find(task) !=
                infinite_energy_dispatch_demand.end();
            job.actual_dispatch =
                actual_dispatch.find(task) != actual_dispatch.end();
            job.is_top4 = rank < 4;
            job.is_bottom6 = rank >= 4;
            job.incremental_energy_cost_j = cost_it->second;
            job.exclusion_reason = reason_it->second;
            record.jobs.push_back(std::move(job));
        }
        return record;
    }

    namespace {
        bool isKnownExclusionReason(DecisionExclusionReason reason) {
            switch (reason) {
                case DecisionExclusionReason::None:
                case DecisionExclusionReason::CpuCapacity:
                case DecisionExclusionReason::TimingDefer:
                case DecisionExclusionReason::DirectEnergyShortage:
                case DecisionExclusionReason::BlockHeadOfLine:
                case DecisionExclusionReason::SyncAtomicUnaffordable:
                case DecisionExclusionReason::StEnergyChargeWait:
                    return true;
            }
            return false;
        }

        bool isEnergyExclusionReason(DecisionExclusionReason reason) {
            switch (reason) {
                case DecisionExclusionReason::DirectEnergyShortage:
                case DecisionExclusionReason::BlockHeadOfLine:
                case DecisionExclusionReason::SyncAtomicUnaffordable:
                case DecisionExclusionReason::StEnergyChargeWait:
                    return true;
                case DecisionExclusionReason::None:
                case DecisionExclusionReason::CpuCapacity:
                case DecisionExclusionReason::TimingDefer:
                    return false;
            }
            throw std::invalid_argument("unknown decision exclusion reason");
        }

        std::int64_t tickValue(MetaSim::Tick value) {
            return static_cast<std::int64_t>(value);
        }

        bool observabilityApproximatelyEqual(double lhs, double rhs) {
            const double scale = std::max(
                1.0, std::max(std::abs(lhs), std::abs(rhs)));
            return std::abs(lhs - rhs) <= 1e-9 * scale;
        }

        void validateEnergySummaryValues(
            const EnergySummary &summary,
            std::uint64_t horizon,
            bool require_complete_horizon) {
            const double values[] = {
                summary.offered_energy_j,
                summary.credited_energy_j,
                summary.clipped_energy_j,
                summary.consumed_energy_j,
                summary.battery_min_j,
                summary.battery_max_j,
                summary.battery_final_j,
            };
            for (double value : values) {
                if (!std::isfinite(value) || value < 0.0) {
                    throw std::invalid_argument(
                        "observability energy values must be finite and non-negative");
                }
            }
            if (!observabilityApproximatelyEqual(
                    summary.offered_energy_j,
                    summary.credited_energy_j + summary.clipped_energy_j)) {
                throw std::invalid_argument(
                    "observability offered energy does not reconcile");
            }
            if (summary.battery_min_j > summary.battery_final_j ||
                summary.battery_final_j > summary.battery_max_j) {
                throw std::invalid_argument(
                    "observability battery bounds are inconsistent");
            }
            if (summary.battery_empty_ticks >
                    summary.observed_energy_intervals ||
                summary.battery_full_ticks >
                    summary.observed_energy_intervals ||
                summary.observed_energy_intervals > horizon ||
                (require_complete_horizon &&
                 summary.observed_energy_intervals != horizon)) {
                throw std::invalid_argument(
                    "observability energy counters conflict with the horizon");
            }
        }

        std::vector<ObservabilityTaskMetadata> validatedTaskMetadata(
            const std::vector<ObservabilityTaskMetadata> &metadata) {
            if (metadata.size() != B4_EXPECTED_TASK_COUNT) {
                throw std::invalid_argument(
                    "schema3 observability metadata must contain exactly ten tasks");
            }
            std::set<std::string> names;
            std::set<std::uint32_t> ranks;
            for (const auto &task : metadata) {
                if (task.task_name.empty() ||
                    !names.insert(task.task_name).second ||
                    !ranks.insert(task.priority_rank).second) {
                    throw std::invalid_argument(
                        "schema3 observability task names and ranks must be unique");
                }
            }
            for (std::uint32_t rank = 0;
                 rank < B4_EXPECTED_TASK_COUNT;
                 ++rank) {
                if (ranks.find(rank) == ranks.end()) {
                    throw std::invalid_argument(
                        "schema3 observability ranks must cover zero through nine");
                }
            }
            std::vector<ObservabilityTaskMetadata> sorted = metadata;
            std::sort(
                sorted.begin(), sorted.end(),
                [](const ObservabilityTaskMetadata &lhs,
                   const ObservabilityTaskMetadata &rhs) {
                    return lhs.priority_rank < rhs.priority_rank;
                });
            return sorted;
        }
    } // namespace

    static std::string exactDoubleString(double value) {
        std::ostringstream out;
        out << std::setprecision(std::numeric_limits<double>::max_digits10)
            << value;
        return out.str();
    }

    MechanismSummaryAccumulator::MechanismSummaryAccumulator(
        std::uint64_t horizon_ticks) {
        reset(horizon_ticks);
    }

    void MechanismSummaryAccumulator::reset(
        std::uint64_t horizon_ticks) {
        _configured = true;
        _finalized = false;
        _horizon_ticks = horizon_ticks;
        _next_tick = 0;
        _processor_count = 0;
        _summary = MechanismSummary{};
    }

    void MechanismSummaryAccumulator::observe(
        const DecisionRecord &record) {
        if (!_configured) {
            throw std::logic_error(
                "mechanism summary has not been configured");
        }
        if (_finalized) {
            throw std::logic_error(
                "mechanism summary has already been finalized");
        }
        if (record.tick < 0 ||
            static_cast<std::uint64_t>(record.tick) >= _horizon_ticks) {
            throw std::out_of_range(
                "decision tick must be within [0, horizon)");
        }
        if (static_cast<std::uint64_t>(record.tick) != _next_tick) {
            throw std::logic_error(
                "decision ticks must be complete and strictly increasing");
        }
        if (record.processor_count == 0) {
            throw std::invalid_argument(
                "decision processor count must be positive");
        }
        if (_processor_count == 0) {
            _processor_count = record.processor_count;
        } else if (_processor_count != record.processor_count) {
            throw std::invalid_argument(
                "decision processor count changed within one run");
        }
        if (!std::isfinite(record.available_energy_j) ||
            record.available_energy_j < 0.0 ||
            !std::isfinite(record.energy_epsilon_j) ||
            record.energy_epsilon_j < 0.0) {
            throw std::invalid_argument(
                "decision energy values must be finite and non-negative");
        }
        if ((record.sync_batch_reject &&
             !record.sync_batch_evaluation) ||
            (record.positive_slack_deferral &&
             !record.alap_deferral_opportunity) ||
            (record.st_slack_charging_wait &&
             !record.st_charging_opportunity)) {
            throw std::invalid_argument(
                "decision mechanism actual facts require their opportunity facts");
        }

        std::set<std::string> job_ids;
        std::set<std::uint32_t> priority_ranks;
        std::size_t actual_dispatch_count = 0;
        std::size_t infinite_demand_count = 0;
        std::vector<const DecisionJobRecord *> candidates;

        for (const DecisionJobRecord &job : record.jobs) {
            if (job.job_id.empty() || job.task_name.empty()) {
                throw std::invalid_argument(
                    "decision jobs require owned non-empty identities");
            }
            if (!job_ids.insert(job.job_id).second ||
                !priority_ranks.insert(job.priority_rank).second) {
                throw std::invalid_argument(
                    "decision job identities and priority ranks must be unique");
            }
            if (!std::isfinite(job.incremental_energy_cost_j) ||
                job.incremental_energy_cost_j < 0.0) {
                throw std::invalid_argument(
                    "decision job energy cost must be finite and non-negative");
            }
            if (!isKnownExclusionReason(job.exclusion_reason)) {
                throw std::invalid_argument(
                    "unknown decision exclusion reason");
            }
            if (job.is_top4 == job.is_bottom6) {
                throw std::invalid_argument(
                    "decision job must belong to exactly one frozen priority group");
            }
            if ((job.infinite_energy_dispatch_demand ||
                 job.actual_dispatch) &&
                !job.candidate) {
                throw std::invalid_argument(
                    "dispatch membership requires candidate membership");
            }
            if (job.actual_dispatch) {
                if (job.exclusion_reason != DecisionExclusionReason::None) {
                    throw std::invalid_argument(
                        "actually dispatched jobs cannot have an exclusion reason");
                }
                ++actual_dispatch_count;
            } else if (job.candidate) {
                if (job.exclusion_reason == DecisionExclusionReason::None ||
                    job.exclusion_reason ==
                        DecisionExclusionReason::TimingDefer) {
                    throw std::invalid_argument(
                        "excluded candidates require a non-timing reason");
                }
            } else if (job.exclusion_reason !=
                       DecisionExclusionReason::TimingDefer) {
                throw std::invalid_argument(
                    "non-candidates must be explicitly timing-deferred");
            }
            if (job.infinite_energy_dispatch_demand) {
                ++infinite_demand_count;
                if (!job.actual_dispatch &&
                    !isEnergyExclusionReason(job.exclusion_reason)) {
                    throw std::invalid_argument(
                        "infinite-energy demand may only be removed by energy");
                }
            }
            if (job.candidate) {
                candidates.push_back(&job);
            }
        }
        if (actual_dispatch_count > record.processor_count ||
            infinite_demand_count > record.processor_count) {
            throw std::invalid_argument(
                "decision dispatch count exceeds processor capacity");
        }

        std::sort(
            candidates.begin(), candidates.end(),
            [](const DecisionJobRecord *lhs,
               const DecisionJobRecord *rhs) {
                return lhs->priority_rank < rhs->priority_rank;
            });
        for (std::size_t i = 0; i < candidates.size(); ++i) {
            const bool expected_infinite_demand =
                i < record.processor_count;
            if (candidates[i]->infinite_energy_dispatch_demand !=
                expected_infinite_demand) {
                throw std::invalid_argument(
                    "infinite-energy demand must be the native top-M candidate set");
            }
        }

        const DecisionJobRecord *blocked_anchor = nullptr;
        bool bypass_opportunity = false;
        double residual_energy = record.available_energy_j;
        std::size_t counterfactual_dispatch_count = 0;
        for (std::size_t i = 0;
             i < candidates.size() &&
             counterfactual_dispatch_count < record.processor_count;
             ++i) {
            const DecisionJobRecord &job = *candidates[i];
            if (job.incremental_energy_cost_j <=
                residual_energy + record.energy_epsilon_j) {
                residual_energy = std::max(
                    0.0, residual_energy - job.incremental_energy_cost_j);
                ++counterfactual_dispatch_count;
                continue;
            }

            blocked_anchor = &job;
            for (std::size_t j = i + 1; j < candidates.size(); ++j) {
                if (candidates[j]->incremental_energy_cost_j <=
                    residual_energy + record.energy_epsilon_j) {
                    bypass_opportunity = true;
                    break;
                }
            }
            break;
        }

        bool actual_bypass = false;
        std::uint64_t low_priority_bypass_cores = 0;
        if (bypass_opportunity && blocked_anchor != nullptr &&
            !blocked_anchor->actual_dispatch &&
            isEnergyExclusionReason(blocked_anchor->exclusion_reason)) {
            for (const DecisionJobRecord *job : candidates) {
                if (job->priority_rank <= blocked_anchor->priority_rank ||
                    !job->actual_dispatch) {
                    continue;
                }
                actual_bypass = true;
                if (job->is_bottom6) {
                    ++low_priority_bypass_cores;
                }
            }
        }

        bool hp_dispatch_demand = false;
        std::uint64_t hp_energy_blocked_jobs = 0;
        for (const DecisionJobRecord &job : record.jobs) {
            if (job.is_top4 &&
                job.infinite_energy_dispatch_demand) {
                hp_dispatch_demand = true;
                if (!job.actual_dispatch &&
                    isEnergyExclusionReason(job.exclusion_reason)) {
                    ++hp_energy_blocked_jobs;
                }
            }
        }

        if (bypass_opportunity) {
            ++_summary.bypass_opportunity_ticks;
        }
        if (actual_bypass) {
            ++_summary.actual_bypass_ticks;
            _summary.low_priority_bypass_core_ticks +=
                low_priority_bypass_cores;
        }
        if (hp_dispatch_demand) {
            ++_summary.hp_dispatch_demand_ticks;
        }
        if (hp_energy_blocked_jobs > 0) {
            ++_summary.hp_energy_blocked_ticks;
            _summary.hp_energy_blocked_job_ticks +=
                hp_energy_blocked_jobs;
        }
        if (record.sync_batch_evaluation) {
            ++_summary.sync_batch_evaluation_ticks;
        }
        if (record.sync_batch_reject) {
            ++_summary.sync_batch_reject_ticks;
        }
        if (record.alap_deferral_opportunity) {
            ++_summary.alap_deferral_opportunity_ticks;
        }
        if (record.positive_slack_deferral) {
            ++_summary.positive_slack_deferral_ticks;
        }
        if (record.st_charging_opportunity) {
            ++_summary.st_charging_opportunity_ticks;
        }
        if (record.st_slack_charging_wait) {
            ++_summary.st_slack_charging_wait_ticks;
        }
        ++_summary.observed_decision_ticks;
        ++_next_tick;
    }

    const MechanismSummary &MechanismSummaryAccumulator::finalize() {
        if (!_configured) {
            throw std::logic_error(
                "mechanism summary has not been configured");
        }
        if (_summary.observed_decision_ticks != _horizon_ticks ||
            _next_tick != _horizon_ticks) {
            throw std::logic_error(
                "mechanism summary is missing decision ticks");
        }
        if (_summary.bypass_opportunity_ticks > _horizon_ticks ||
            _summary.actual_bypass_ticks >
                _summary.bypass_opportunity_ticks ||
            _summary.hp_dispatch_demand_ticks > _horizon_ticks ||
            _summary.hp_energy_blocked_ticks >
                _summary.hp_dispatch_demand_ticks ||
            _summary.sync_batch_evaluation_ticks > _horizon_ticks ||
            _summary.sync_batch_reject_ticks >
                _summary.sync_batch_evaluation_ticks ||
            _summary.alap_deferral_opportunity_ticks > _horizon_ticks ||
            _summary.positive_slack_deferral_ticks >
                _summary.alap_deferral_opportunity_ticks ||
            _summary.st_charging_opportunity_ticks > _horizon_ticks ||
            _summary.st_slack_charging_wait_ticks >
                _summary.st_charging_opportunity_ticks ||
            (_processor_count > 0 &&
             _summary.low_priority_bypass_core_ticks >
                 _summary.actual_bypass_ticks * _processor_count) ||
            (_processor_count > 0 &&
             _summary.hp_energy_blocked_job_ticks >
                 _summary.hp_energy_blocked_ticks *
                     std::min<std::size_t>(
                         _processor_count,
                         B4_TOP_PRIORITY_TASK_COUNT))) {
            throw std::logic_error(
                "mechanism summary counter bounds are inconsistent");
        }
        _finalized = true;
        return _summary;
    }

    void PerTaskLifecycleAccumulator::reset(std::int64_t horizon_ms) {
        if (horizon_ms < 0) {
            throw std::invalid_argument(
                "lifecycle horizon must be non-negative");
        }
        _configured = true;
        _finalized = false;
        _frozen_task_universe = false;
        _horizon_ms = horizon_ms;
        _task_summaries.clear();
        _relative_deadlines_ms.clear();
        _active_jobs.clear();
    }

    void PerTaskLifecycleAccumulator::reset(
        std::int64_t horizon_ms,
        const std::vector<ObservabilityTaskMetadata> &metadata) {
        reset(horizon_ms);
        std::set<std::string> names;
        std::set<std::uint32_t> ranks;
        for (const auto &task : metadata) {
            if (task.task_name.empty() ||
                !names.insert(task.task_name).second ||
                !ranks.insert(task.priority_rank).second) {
                throw std::invalid_argument(
                    "frozen lifecycle metadata must have unique names and ranks");
            }
            PerTaskLifecycleSummary summary;
            summary.task_name = task.task_name;
            _task_summaries.emplace(task.task_name, std::move(summary));
            if (task.relative_deadline_ms > 0) {
                _relative_deadlines_ms.emplace(
                    task.task_name, task.relative_deadline_ms);
            }
        }
        _frozen_task_universe = true;
    }

    void PerTaskLifecycleAccumulator::validateEvent(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t event_time_ms) const {
        if (!_configured) {
            throw std::logic_error(
                "lifecycle summary has not been configured");
        }
        if (_finalized) {
            throw std::logic_error(
                "lifecycle summary has already been finalized");
        }
        if (task_name.empty() || release_time_ms < 0 ||
            event_time_ms < release_time_ms ||
            event_time_ms > _horizon_ms) {
            throw std::invalid_argument(
                "invalid bounded lifecycle event");
        }
        if (_frozen_task_universe &&
            _task_summaries.find(task_name) == _task_summaries.end()) {
            throw std::invalid_argument(
                "lifecycle task is outside the frozen task universe");
        }
    }

    void PerTaskLifecycleAccumulator::closeRunning(
        const JobIdentity &job,
        ActiveJobState &state,
        std::int64_t close_time_ms) {
        if (!state.running) return;
        if (close_time_ms < state.running_since_ms) {
            throw std::logic_error(
                "lifecycle running interval closes before it starts");
        }
        auto summary_it = _task_summaries.find(job.first);
        if (summary_it == _task_summaries.end()) {
            throw std::logic_error(
                "lifecycle running job has no task summary");
        }
        summary_it->second.executed_core_ticks +=
            static_cast<std::uint64_t>(
                close_time_ms - state.running_since_ms);
        state.running = false;
    }

    void PerTaskLifecycleAccumulator::onRelease(
        const std::string &task_name,
        std::int64_t release_time_ms) {
        validateEvent(task_name, release_time_ms, release_time_ms);
        if (release_time_ms == _horizon_ms) return;

        const JobIdentity job{task_name, release_time_ms};
        if (!_active_jobs.emplace(job, ActiveJobState{}).second) {
            throw std::logic_error("duplicate lifecycle release");
        }
        auto &summary = _task_summaries[task_name];
        summary.task_name = task_name;
        ++summary.released_jobs;
        const auto deadline_it = _relative_deadlines_ms.find(task_name);
        if (deadline_it != _relative_deadlines_ms.end() &&
            deadline_it->second <= static_cast<std::uint64_t>(
                _horizon_ms - release_time_ms)) {
            ++summary.adjudicable_jobs;
        }
    }

    void PerTaskLifecycleAccumulator::onSchedule(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t schedule_time_ms) {
        validateEvent(task_name, release_time_ms, schedule_time_ms);
        if (release_time_ms == _horizon_ms ||
            schedule_time_ms == _horizon_ms) {
            return;
        }
        const JobIdentity job{task_name, release_time_ms};
        auto active_it = _active_jobs.find(job);
        if (active_it == _active_jobs.end()) {
            throw std::logic_error(
                "scheduled lifecycle job is not active");
        }
        // A migration may expose a second schedule callback at the same
        // instant.  Keeping the original opening time prevents double count.
        if (!active_it->second.running) {
            active_it->second.running = true;
            active_it->second.running_since_ms = schedule_time_ms;
        }
    }

    void PerTaskLifecycleAccumulator::onDeschedule(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t deschedule_time_ms) {
        validateEvent(task_name, release_time_ms, deschedule_time_ms);
        if (release_time_ms == _horizon_ms) return;
        const JobIdentity job{task_name, release_time_ms};
        auto active_it = _active_jobs.find(job);
        if (active_it == _active_jobs.end()) {
            throw std::logic_error(
                "descheduled lifecycle job is not active");
        }
        closeRunning(job, active_it->second, deschedule_time_ms);
    }

    void PerTaskLifecycleAccumulator::onCompletion(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t completion_time_ms) {
        validateEvent(task_name, release_time_ms, completion_time_ms);
        if (release_time_ms == _horizon_ms) return;
        const JobIdentity job{task_name, release_time_ms};
        auto active_it = _active_jobs.find(job);
        if (active_it == _active_jobs.end()) {
            throw std::logic_error(
                "completed lifecycle job is not active");
        }
        closeRunning(job, active_it->second, completion_time_ms);

        auto &summary = _task_summaries.at(task_name);
        const auto response_time = static_cast<std::uint64_t>(
            completion_time_ms - release_time_ms);
        ++summary.completed_jobs;
        ++summary.completed_response_time_count;
        summary.completed_response_time_sum_ms += response_time;
        summary.completed_response_time_max_ms = std::max(
            summary.completed_response_time_max_ms, response_time);
        _active_jobs.erase(active_it);
    }

    void PerTaskLifecycleAccumulator::onDeadlineMiss(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t miss_time_ms) {
        validateEvent(task_name, release_time_ms, miss_time_ms);
        if (release_time_ms == _horizon_ms) return;
        const JobIdentity job{task_name, release_time_ms};
        auto active_it = _active_jobs.find(job);
        if (active_it == _active_jobs.end()) {
            throw std::logic_error(
                "deadline-missed lifecycle job is not active");
        }
        if (active_it->second.deadline_miss_recorded) return;
        active_it->second.deadline_miss_recorded = true;
        auto &summary = _task_summaries.at(task_name);
        const auto deadline_it = _relative_deadlines_ms.find(task_name);
        if (deadline_it == _relative_deadlines_ms.end() ||
            deadline_it->second <= static_cast<std::uint64_t>(
                _horizon_ms - release_time_ms)) {
            ++summary.deadline_miss_jobs;
        }
    }

    void PerTaskLifecycleAccumulator::onKill(
        const std::string &task_name,
        std::int64_t release_time_ms,
        std::int64_t kill_time_ms) {
        validateEvent(task_name, release_time_ms, kill_time_ms);
        if (release_time_ms == _horizon_ms) return;
        const JobIdentity job{task_name, release_time_ms};
        auto active_it = _active_jobs.find(job);
        if (active_it == _active_jobs.end()) {
            throw std::logic_error(
                "killed lifecycle job is not active");
        }
        closeRunning(job, active_it->second, kill_time_ms);
        ++_task_summaries.at(task_name).terminated_jobs;
        _active_jobs.erase(active_it);
    }

    void PerTaskLifecycleAccumulator::finalize(
        std::int64_t horizon_ms) {
        if (!_configured) {
            throw std::logic_error(
                "lifecycle summary has not been configured");
        }
        if (horizon_ms != _horizon_ms) {
            throw std::invalid_argument(
                "lifecycle summary must finalize at its horizon");
        }
        if (_finalized) return;

        for (auto &entry : _active_jobs) {
            closeRunning(entry.first, entry.second, _horizon_ms);
            ++_task_summaries.at(
                entry.first.first).unfinished_at_horizon_jobs;
        }
        _active_jobs.clear();
        _finalized = true;
    }

    std::vector<PerTaskLifecycleSummary>
    PerTaskLifecycleAccumulator::summaries() const {
        std::vector<PerTaskLifecycleSummary> result;
        result.reserve(_task_summaries.size());
        for (const auto &entry : _task_summaries) {
            result.push_back(entry.second);
        }
        return result;
    }

    bool PerTaskLifecycleAccumulator::hasActiveJob(
        const std::string &task_name,
        std::int64_t release_time_ms) const {
        return _active_jobs.find(
            JobIdentity{task_name, release_time_ms}) !=
            _active_jobs.end();
    }

    JSONTrace::JSONTrace(const string &name) {
        fd.open(name.c_str());
        fd << "{" << std::endl;
        fd << "    \"events\" : [" << std::endl;
        first_event = true;
        max_time = MetaSim::Tick(-1);
        _observed_simulation_end = MetaSim::Tick(-1);
        _simulation_completed = false;
        _simulation_completion_reason = "not_completed";
        _release_cutoff_enabled = false;
        _release_horizon = MetaSim::Tick(-1);
        _observation_horizon = MetaSim::Tick(-1);
        _run_generation = std::numeric_limits<std::uint64_t>::max();
        _energy_provider = nullptr;
        _semantic_trace_enabled = false;
        _observability_summary_state =
            ObservabilitySummaryState::Disabled;
        _observability_summary_horizon = MetaSim::Tick(-1);
        _trace_schema_version = TRACE_SCHEMA_VERSION;
        _observability_summary_contract_version =
            B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION;
        _b4_observability_schema_enabled = false;
        _observability_payload_sealed = false;
        _observability_energy_summary_set = false;
    }

    JSONTrace::JSONTrace(const string &name, MetaSim::Tick max) {
        fd.open(name.c_str());
        fd << "{" << std::endl;
        fd << "    \"events\" : [" << std::endl;
        first_event = true;
        max_time = max;
        _observed_simulation_end = MetaSim::Tick(-1);
        _simulation_completed = false;
        _simulation_completion_reason = "not_completed";
        _release_cutoff_enabled = false;
        _release_horizon = MetaSim::Tick(-1);
        _observation_horizon = MetaSim::Tick(-1);
        _run_generation = std::numeric_limits<std::uint64_t>::max();
        _energy_provider = nullptr;
        _semantic_trace_enabled = false;
        _observability_summary_state =
            ObservabilitySummaryState::Disabled;
        _observability_summary_horizon = MetaSim::Tick(-1);
        _trace_schema_version = TRACE_SCHEMA_VERSION;
        _observability_summary_contract_version =
            B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION;
        _b4_observability_schema_enabled = false;
        _observability_payload_sealed = false;
        _observability_energy_summary_set = false;
    }

    // V98修复：显式清空容器，避免析构顺序问题
    JSONTrace::~JSONTrace() {
        fd << "]," << std::endl;
        fd << "    \"trace_schema_version\": " << _trace_schema_version
           << "," << std::endl;
        fd << "    \"run_count\": " << _run_generations_seen.size()
           << "," << std::endl;
        fd << "    \"target_run_generation\": " << _run_generation
           << "," << std::endl;
        fd << "    \"run_generation\": " << _run_generation << ","
           << std::endl;
        fd << "    \"run_id\": \"" << escapeJson(_run_id) << "\","
           << std::endl;
        if (_same_slot_energy) {
            fd << "    \"energy_timing\": \"HARVEST_BEFORE_DEBIT\",\n";
            fd << "    \"event_energy_semantics\": "
                  "\"decision_budget_or_stored_boundary\",\n";
        }
        if (_same_slot_snapshot_set) {
            const auto &snap = _same_slot_snapshot;
            const auto &energy = snap.summary;
            fd << "    \"same_slot_energy_summary\": {"
               << "\"initial_energy_j\":" << exactDoubleString(snap.initial_energy_j)
               << ",\"capacity_j\":" << exactDoubleString(snap.capacity_j)
               << ",\"offered_energy_j\":" << exactDoubleString(energy.offered_energy_j)
               << ",\"credited_energy_j\":" << exactDoubleString(energy.credited_energy_j)
               << ",\"clipped_energy_j\":" << exactDoubleString(energy.clipped_energy_j)
               << ",\"consumed_energy_j\":" << exactDoubleString(energy.consumed_energy_j)
               << ",\"battery_final_j\":" << exactDoubleString(energy.battery_final_j)
               << ",\"battery_min_j\":" << exactDoubleString(energy.battery_min_j)
               << ",\"battery_max_j\":" << exactDoubleString(energy.battery_max_j)
               << ",\"observed_energy_intervals\":" << energy.observed_energy_intervals
               << "},\n";
        }
        fd << "    \"taskset_semantic_hash\": \""
           << escapeJson(_taskset_semantic_hash) << "\"," << std::endl;
        fd << "    \"configured_scheduler\": \""
           << escapeJson(_configured_scheduler) << "\"," << std::endl;
        fd << "    \"scheduler_display_name\": \""
           << escapeJson(_scheduler_display_name) << "\"," << std::endl;
        fd << "    \"scheduler_implementation\": \""
           << escapeJson(_scheduler_implementation) << "\"," << std::endl;
        fd << "    \"scheduler_rtti_name\": \""
           << escapeJson(_scheduler_rtti_name) << "\"," << std::endl;
        fd << "    \"expected_simulation_horizon_ms\": "
           << max_time << "," << std::endl;
        fd << "    \"observed_simulation_end_ms\": "
           << _observed_simulation_end << "," << std::endl;
        fd << "    \"simulation_completed\": "
           << (_simulation_completed ? "true" : "false") << ","
           << std::endl;
        if (_release_cutoff_enabled) {
            fd << "    \"simulator_trace_contract_version\": \""
               << (_same_slot_energy ? "ASAP_BLOCK_SAME_SLOT_RELEASE_CUTOFF_V1"
                                     : "ASAP_BLOCK_V9_3_RELEASE_CUTOFF_TRACE_V2")
               << "\","
               << std::endl;
            fd << "    \"release_horizon_ms\": " << _release_horizon
               << "," << std::endl;
            fd << "    \"observation_horizon_ms\": "
               << _observation_horizon << "," << std::endl;
            fd << "    \"release_cutoff_enabled\": true,"
               << std::endl;
            fd << "    \"observation_horizon_reached\": "
               << (
                      _simulation_completed &&
                              _observed_simulation_end ==
                                  _observation_horizon
                      ? "true"
                      : "false"
                  )
               << "," << std::endl;
        }
        if (_trace_schema_version ==
                B4_OBSERVABILITY_TRACE_SCHEMA_VERSION &&
            _observability_payload_sealed) {
            writeSealedObservabilityPayload();
        }
        fd << "    \"simulation_completion_reason\": \""
           << escapeJson(_simulation_completion_reason) << "\"" << std::endl;
        fd << "}" << std::endl;

        // 先清空所有容器
        _task_start_times.clear();
        _task_start_consumed.clear();
        _deadline_missed_tasks.clear();
        _logged_deadline_misses.clear();
        _pending_forced_dline_miss.clear();

        fd.close();
    }

    // ⭐ 写入全局能量信息
    void JSONTrace::writeEnergyInfo() {
        if (_energy_provider) {
            const double current =
                _energy_provider->getCurrentEnergy() * 1000.0;
            const double consumed =
                _energy_provider->getTotalEnergyConsumed() * 1000.0;
            const double harvested =
                _energy_provider->getTotalEnergyHarvested() * 1000.0;
            if (_release_cutoff_enabled) {
                fd << ", \"current_energy_mJ\": "
                   << exactDoubleString(current);
                fd << ", \"total_consumed_mJ\": "
                   << exactDoubleString(consumed);
                fd << ", \"total_harvested_mJ\": "
                   << exactDoubleString(harvested);
            } else {
                fd << ", \"current_energy_mJ\": " << current;
                fd << ", \"total_consumed_mJ\": " << consumed;
                fd << ", \"total_harvested_mJ\": " << harvested;
            }
        }
    }

    void JSONTrace::setReleaseObservationWindow(
        MetaSim::Tick release_horizon,
        MetaSim::Tick observation_horizon) {
        if (release_horizon <= MetaSim::Tick(0) ||
            observation_horizon <= release_horizon ||
            (max_time >= MetaSim::Tick(0) &&
             max_time != observation_horizon)) {
            throw std::invalid_argument(
                "invalid release/observation trace window");
        }
        _release_cutoff_enabled = true;
        _release_horizon = release_horizon;
        _observation_horizon = observation_horizon;
    }

    void JSONTrace::logReleaseEnergySnapshots(
        const std::string &scheduler,
        double available_energy_mJ,
        const std::vector<ReleaseEnergySnapshotJob> &released_jobs) {
        if (!_release_cutoff_enabled || released_jobs.empty())
            return;
        if (scheduler.empty() ||
            (!_configured_scheduler.empty() &&
             scheduler != _configured_scheduler) ||
            !std::isfinite(available_energy_mJ) ||
            available_energy_mJ < 0.0) {
            throw std::invalid_argument(
                "invalid release energy snapshot material");
        }

        std::set<std::pair<std::string, MetaSim::Tick::impl_t>> seen;
        for (const auto &job : released_jobs) {
            const auto arrival =
                static_cast<MetaSim::Tick::impl_t>(job.arrival_time);
            if (job.task_name.empty() ||
                job.arrival_time != SIMUL.getTime() ||
                !seen.emplace(job.task_name, arrival).second) {
                throw std::invalid_argument(
                    "invalid release energy snapshot job");
            }
            beginEvent();
            fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
            fd << "\"event_type\": \"release_energy_snapshot\", ";
            fd << "\"task_name\": \"" << escapeJson(job.task_name)
               << "\", ";
            fd << "\"arrival_time\": \"" << job.arrival_time << "\", ";
            fd << "\"available_energy_mJ\": "
               << exactDoubleString(available_energy_mJ) << ", ";
            fd << "\"sampling_stage\": \""
               << (_same_slot_energy ? "pre_harvest_pre_consumption"
                                     : "post_harvest_pre_consumption")
               << "\", ";
            fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
            fd << "\"trace_contract_version\": \""
               << (_same_slot_energy ? "ASAP_BLOCK_SAME_SLOT_RELEASE_CUTOFF_V1"
                                     : "ASAP_BLOCK_V9_3_RELEASE_CUTOFF_TRACE_V2")
               << "\"}";
        }
    }

    // ⭐ 写入任务能量信息
    void JSONTrace::writeTaskEnergyInfo(AbsRTTask *task) {
        if (_energy_provider && task) {
            fd << ", \"task_unit_energy_mJ\": " << (_energy_provider->getTaskUnitEnergy(task) * 1000.0);
            fd << ", \"task_total_energy_mJ\": " << (_energy_provider->getTaskTotalEnergy(task) * 1000.0);
        }
    }

    void JSONTrace::writeDeadlineMissNow(Task &tt,
                                         MetaSim::Tick release_time,
                                         MetaSim::Tick absolute_deadline,
                                         const std::string &reason) {
        ensureCurrentRun();
        AbsRTTask *task = dynamic_cast<AbsRTTask *>(&tt);
        if (!task) return;
        if (max_time >= 0 && SIMUL.getTime() > max_time) return;

        const double remaining_execution =
            std::max(0.0, tt.getRemainingWCET());
        // A same-tick completion/deadline ordering may invoke the deadline
        // callback after the job has reached zero remaining work.  Such a job
        // is not a miss and would violate the formal miss-payload contract.
        if (remaining_execution <= 0.0) return;

        const bool observe_lifecycle =
            shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon;
        const auto job_key = std::make_pair(
            task,
            static_cast<MetaSim::Tick::impl_t>(release_time));
        if (!_logged_deadline_misses.insert(job_key).second) return;

        if (observe_lifecycle) {
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), tickValue(release_time))) {
                _lifecycle_summary.onRelease(
                    tt.getName(), tickValue(release_time));
            }
            _lifecycle_summary.onDeadlineMiss(
                tt.getName(),
                tickValue(release_time),
                tickValue(SIMUL.getTime()));
        }

        _deadline_missed_tasks.insert(task);
        _task_start_times.erase(task);
        _task_start_consumed.erase(task);

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"dline_miss\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        fd << "\"job_id\": \"" << escapeJson(tt.getName()) << "@"
           << release_time << "\", ";
        fd << "\"arrival_time\": \"" << release_time << "\", ";
        fd << "\"deadline\": \"" << absolute_deadline << "\", ";
        fd << "\"remaining_execution_ms\": " << remaining_execution << ", ";
        fd << "\"miss_amount\": \""
           << (SIMUL.getTime() - absolute_deadline) << "\"";
        writeEnergyInfo();
        fd << ", \"reason\": \"" << escapeJson(reason) << "\"";
        fd << "}";
    }

    // ⭐ 写入Early Abort强制注入的dline_miss事件
    void JSONTrace::writeForcedDlineMissNow(AbsRTTask *task, const std::string &reason) {
        if (!task) return;

        Task *tt = dynamic_cast<Task*>(task);
        if (!tt) return;
        writeDeadlineMissNow(
            *tt, tt->getLastArrival(), tt->getDeadline(), reason);
    }

    void JSONTrace::beginEvent() {
        ensureCurrentRun();
        if (!first_event)
            fd << "," << std::endl;
        else
            first_event = false;
        fd << "{ \"run_generation\": " << _run_generation << ", ";
    }

    void JSONTrace::beginRun(std::uint64_t generation) {
        _run_generations_seen.insert(generation);
        if (_run_generation == generation) return;
        _run_generation = generation;
        _task_start_times.clear();
        _task_start_consumed.clear();
        _pending_deschedule_reasons.clear();
        _deadline_missed_tasks.clear();
        _logged_deadline_misses.clear();
        _pending_forced_dline_miss.clear();
        if (_observability_summary_state !=
            ObservabilitySummaryState::Disabled) {
            resetObservabilityRunState();
        }
        _observed_simulation_end = MetaSim::Tick(-1);
        _simulation_completed = false;
        _simulation_completion_reason = "not_completed";
    }

    void JSONTrace::ensureCurrentRun() {
        beginRun(SIMUL.getRunGeneration());
    }

    bool JSONTrace::shouldAccumulateLifecycleSummary() const {
        return _observability_summary_state ==
            ObservabilitySummaryState::Enabled;
    }

    void JSONTrace::resetObservabilityRunState() {
        _mechanism_summary.reset(
            static_cast<std::uint64_t>(
                tickValue(_observability_summary_horizon)));
        if (_b4_observability_schema_enabled) {
            _lifecycle_summary.reset(
                tickValue(_observability_summary_horizon),
                _observability_task_metadata);
        } else {
            _lifecycle_summary.reset(
                tickValue(_observability_summary_horizon));
        }
        _observability_summary_state = ObservabilitySummaryState::Enabled;
        _observability_payload_sealed = false;
        _observability_energy_summary_set = false;
        _observability_energy_summary = EnergySummary{};
        _sealed_mechanism_summary = MechanismSummary{};
        _sealed_energy_summary = EnergySummary{};
        _sealed_lifecycle_summaries.clear();
    }

    void JSONTrace::setSimulationOutcome(MetaSim::Tick end_time,
                                         bool completed,
                                         const std::string &reason) {
        ensureCurrentRun();
        _observed_simulation_end = end_time;
        _simulation_completed = completed;
        _simulation_completion_reason = reason;
        beginEvent();
        fd << "\"time\": \"" << end_time << "\", ";
        fd << "\"event_type\": \"simulation_run_outcome\", ";
        fd << "\"simulation_completed\": "
           << (completed ? "true" : "false") << ", ";
        fd << "\"simulation_completion_reason\": \""
           << escapeJson(reason) << "\"}";
    }

    void JSONTrace::enableObservabilitySummaries(MetaSim::Tick horizon) {
        if (_observability_summary_state !=
            ObservabilitySummaryState::Disabled) {
            throw std::logic_error(
                "observability summaries may only be enabled once");
        }
        if (horizon <= MetaSim::Tick(0) ||
            max_time < MetaSim::Tick(0) ||
            horizon > max_time) {
            throw std::invalid_argument(
                "observability summary horizon must be positive and no "
                "greater than the trace horizon");
        }
        ensureCurrentRun();
        _observability_summary_horizon = horizon;
        _mechanism_summary.reset(
            static_cast<std::uint64_t>(tickValue(horizon)));
        _lifecycle_summary.reset(tickValue(horizon));
        _observability_summary_state =
            ObservabilitySummaryState::Enabled;
    }

    void JSONTrace::configureB4ObservabilitySchema3(
        MetaSim::Tick horizon,
        const std::vector<ObservabilityTaskMetadata> &task_metadata,
        int contract_version) {
        if (_b4_observability_schema_enabled ||
            _observability_summary_state !=
                ObservabilitySummaryState::Disabled) {
            throw std::logic_error(
                "schema3 observability may only be configured once");
        }
        if (horizon <= MetaSim::Tick(0) ||
            max_time < MetaSim::Tick(0) ||
            horizon > max_time) {
            throw std::invalid_argument(
                "schema3 observability horizon must be positive and no greater than the trace horizon");
        }
        std::vector<ObservabilityTaskMetadata> sorted =
            validatedTaskMetadata(task_metadata);
        if (contract_version !=
                B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION &&
            contract_version !=
                B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION_V2) {
            throw std::invalid_argument(
                "unsupported observability summary contract version");
        }
        if (contract_version ==
            B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION_V2) {
            for (const auto &task : sorted) {
                if (task.relative_deadline_ms == 0) {
                    throw std::invalid_argument(
                        "contract v2 requires positive relative deadlines");
                }
            }
        }

        _observability_summary_horizon = horizon;
        _observability_task_metadata = std::move(sorted);
        _trace_schema_version = B4_OBSERVABILITY_TRACE_SCHEMA_VERSION;
        _observability_summary_contract_version = contract_version;
        _b4_observability_schema_enabled = true;
        resetObservabilityRunState();
    }

    void JSONTrace::setObservabilityEnergySummary(
        const EnergySummary &summary) {
        ensureCurrentRun();
        if (!_b4_observability_schema_enabled) {
            throw std::logic_error(
                "observability energy summary requires schema3 configuration");
        }
        if (_observability_payload_sealed) {
            throw std::logic_error(
                "sealed observability payload cannot accept energy");
        }
        if (_observability_energy_summary_set) {
            throw std::logic_error(
                "observability energy summary may only be set once");
        }
        validateEnergySummaryValues(
            summary,
            static_cast<std::uint64_t>(
                tickValue(_observability_summary_horizon)),
            false);
        _observability_energy_summary = summary;
        _observability_energy_summary_set = true;
    }

    void JSONTrace::finalizeObservabilitySummaries(
        MetaSim::Tick horizon) {
        ensureCurrentRun();
        if (_observability_summary_state ==
            ObservabilitySummaryState::Disabled) {
            throw std::logic_error(
                "observability summaries have not been enabled");
        }
        if (_observability_summary_state ==
            ObservabilitySummaryState::Finalized) {
            throw std::logic_error(
                "observability summaries have already been finalized");
        }
        if (horizon != _observability_summary_horizon) {
            throw std::invalid_argument(
                "observability summary finalize horizon changed");
        }
        (void)_mechanism_summary.finalize();
        _lifecycle_summary.finalize(tickValue(horizon));
        _observability_summary_state =
            ObservabilitySummaryState::Finalized;
    }

    void JSONTrace::sealObservabilityPayloadForSerialization() {
        ensureCurrentRun();
        if (!_b4_observability_schema_enabled ||
            _trace_schema_version !=
                B4_OBSERVABILITY_TRACE_SCHEMA_VERSION) {
            throw std::logic_error(
                "observability payload sealing requires schema3");
        }
        if (_observability_payload_sealed) {
            throw std::logic_error(
                "observability payload has already been sealed");
        }
        if (_observability_summary_state !=
                ObservabilitySummaryState::Finalized ||
            !_mechanism_summary.isFinalized() ||
            !_lifecycle_summary.isFinalized()) {
            throw std::logic_error(
                "observability summaries must be finalized before sealing");
        }
        if (!_observability_energy_summary_set) {
            throw std::logic_error(
                "observability energy summary is missing");
        }
        if (_observability_task_metadata.size() !=
            B4_EXPECTED_TASK_COUNT) {
            throw std::logic_error(
                "observability task metadata is incomplete");
        }

        const std::uint64_t horizon = static_cast<std::uint64_t>(
            tickValue(_observability_summary_horizon));
        if (_observability_summary_horizon != max_time ||
            (_release_cutoff_enabled &&
             _observability_summary_horizon != _observation_horizon)) {
            throw std::logic_error(
                "schema3 summary horizon must equal the trace duration");
        }

        const MechanismSummary &mechanism = _mechanism_summary.summary();
        const std::size_t processor_count =
            _mechanism_summary.processorCount();
        if (processor_count == 0 ||
            mechanism.observed_decision_ticks != horizon ||
            mechanism.bypass_opportunity_ticks > horizon ||
            mechanism.actual_bypass_ticks >
                mechanism.bypass_opportunity_ticks ||
            mechanism.hp_dispatch_demand_ticks > horizon ||
            mechanism.hp_energy_blocked_ticks >
                mechanism.hp_dispatch_demand_ticks ||
            mechanism.sync_batch_evaluation_ticks > horizon ||
            mechanism.sync_batch_reject_ticks >
                mechanism.sync_batch_evaluation_ticks ||
            mechanism.alap_deferral_opportunity_ticks > horizon ||
            mechanism.positive_slack_deferral_ticks >
                mechanism.alap_deferral_opportunity_ticks ||
            mechanism.st_charging_opportunity_ticks > horizon ||
            mechanism.st_slack_charging_wait_ticks >
                mechanism.st_charging_opportunity_ticks) {
            throw std::logic_error(
                "observability mechanism counter bounds are inconsistent");
        }
        if ((mechanism.actual_bypass_ticks > 0 &&
             (processor_count >
                  std::numeric_limits<std::uint64_t>::max() /
                      mechanism.actual_bypass_ticks ||
              mechanism.low_priority_bypass_core_ticks >
                  mechanism.actual_bypass_ticks * processor_count)) ||
            (mechanism.hp_energy_blocked_ticks > 0 &&
             (std::min<std::size_t>(
                  processor_count,
                  B4_TOP_PRIORITY_TASK_COUNT) >
                  std::numeric_limits<std::uint64_t>::max() /
                      mechanism.hp_energy_blocked_ticks ||
              mechanism.hp_energy_blocked_job_ticks >
                  mechanism.hp_energy_blocked_ticks *
                      std::min<std::size_t>(
                          processor_count,
                          B4_TOP_PRIORITY_TASK_COUNT)))) {
            throw std::logic_error(
                "observability mechanism core-tick bounds are inconsistent");
        }

        const auto lifecycle = _lifecycle_summary.summaries();
        if (lifecycle.size() != B4_EXPECTED_TASK_COUNT) {
            throw std::logic_error(
                "observability lifecycle task count is inconsistent");
        }
        std::map<std::string, PerTaskLifecycleSummary> lifecycle_by_name;
        for (const auto &summary : lifecycle) {
            if (summary.task_name.empty() ||
                !lifecycle_by_name.emplace(
                    summary.task_name, summary).second) {
                throw std::logic_error(
                    "observability lifecycle task identities are inconsistent");
            }
        }

        std::vector<PerTaskLifecycleSummary> ordered_lifecycle;
        ordered_lifecycle.reserve(B4_EXPECTED_TASK_COUNT);
        std::uint64_t total_executed_core_ticks = 0;
        std::size_t top4_count = 0;
        std::size_t bottom6_count = 0;
        for (std::size_t rank = 0;
             rank < _observability_task_metadata.size();
             ++rank) {
            const auto &metadata = _observability_task_metadata[rank];
            if (metadata.priority_rank != rank) {
                throw std::logic_error(
                    "observability task ranks are not contiguous");
            }
            top4_count += metadata.isTop4() ? 1 : 0;
            bottom6_count += metadata.isBottom6() ? 1 : 0;
            const auto summary_it =
                lifecycle_by_name.find(metadata.task_name);
            if (summary_it == lifecycle_by_name.end()) {
                throw std::logic_error(
                    "observability lifecycle metadata join failed");
            }
            const auto &summary = summary_it->second;
            if (summary.completed_jobs > summary.released_jobs ||
                summary.terminated_jobs > summary.released_jobs ||
                summary.unfinished_at_horizon_jobs >
                    summary.released_jobs ||
                summary.completed_jobs >
                    summary.released_jobs - summary.terminated_jobs ||
                summary.completed_jobs + summary.terminated_jobs >
                    summary.released_jobs ||
                summary.unfinished_at_horizon_jobs !=
                    summary.released_jobs - summary.completed_jobs -
                        summary.terminated_jobs ||
                (_observability_summary_contract_version ==
                         B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION_V2
                     ? (summary.adjudicable_jobs > summary.released_jobs ||
                        summary.deadline_miss_jobs >
                            summary.adjudicable_jobs ||
                        summary.completed_response_time_count >
                            summary.completed_jobs)
                     : (summary.deadline_miss_jobs >
                            summary.released_jobs ||
                        summary.completed_response_time_count !=
                            summary.completed_jobs)) ||
                (summary.completed_response_time_count == 0 &&
                 (summary.completed_response_time_sum_ms != 0 ||
                  summary.completed_response_time_max_ms != 0)) ||
                (summary.completed_response_time_count > 0 &&
                 summary.completed_response_time_max_ms >
                     summary.completed_response_time_sum_ms)) {
                throw std::logic_error(
                    "observability lifecycle closure is inconsistent");
            }
            if (summary.executed_core_ticks >
                std::numeric_limits<std::uint64_t>::max() -
                    total_executed_core_ticks) {
                throw std::logic_error(
                    "observability executed-core total overflowed");
            }
            total_executed_core_ticks += summary.executed_core_ticks;
            ordered_lifecycle.push_back(summary);
        }
        if (top4_count != B4_TOP_PRIORITY_TASK_COUNT ||
            bottom6_count != B4_BOTTOM_PRIORITY_TASK_COUNT ||
            (horizon > 0 &&
             processor_count >
                 std::numeric_limits<std::uint64_t>::max() / horizon) ||
            total_executed_core_ticks > horizon * processor_count) {
            throw std::logic_error(
                "observability task groups or executed-core capacity are inconsistent");
        }

        validateEnergySummaryValues(
            _observability_energy_summary, horizon, true);

        _sealed_mechanism_summary = mechanism;
        _sealed_energy_summary = _observability_energy_summary;
        _sealed_lifecycle_summaries = std::move(ordered_lifecycle);
        _observability_payload_sealed = true;
    }

    void JSONTrace::writeSealedObservabilityPayload() {
        fd << "    \"observability_summary_contract_version\": "
           << _observability_summary_contract_version << ","
           << std::endl;
        fd << "    \"observability_summary_horizon_ms\": "
           << _observability_summary_horizon << "," << std::endl;
        fd << "    \"mechanism_summary\": {" << std::endl;
        fd << "        \"bypass_opportunity_ticks\": "
           << _sealed_mechanism_summary.bypass_opportunity_ticks << ","
           << std::endl;
        fd << "        \"actual_bypass_ticks\": "
           << _sealed_mechanism_summary.actual_bypass_ticks << ","
           << std::endl;
        fd << "        \"low_priority_bypass_core_ticks\": "
           << _sealed_mechanism_summary.low_priority_bypass_core_ticks << ","
           << std::endl;
        fd << "        \"hp_dispatch_demand_ticks\": "
           << _sealed_mechanism_summary.hp_dispatch_demand_ticks << ","
           << std::endl;
        fd << "        \"hp_energy_blocked_ticks\": "
           << _sealed_mechanism_summary.hp_energy_blocked_ticks << ","
           << std::endl;
        fd << "        \"hp_energy_blocked_job_ticks\": "
           << _sealed_mechanism_summary.hp_energy_blocked_job_ticks << ","
           << std::endl;
        fd << "        \"observed_decision_ticks\": "
           << _sealed_mechanism_summary.observed_decision_ticks;
        if (_observability_summary_contract_version ==
            B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION_V2) {
            fd << "," << std::endl;
            fd << "        \"sync_batch_evaluation_ticks\": "
               << _sealed_mechanism_summary.sync_batch_evaluation_ticks
               << "," << std::endl;
            fd << "        \"sync_batch_reject_ticks\": "
               << _sealed_mechanism_summary.sync_batch_reject_ticks
               << "," << std::endl;
            fd << "        \"alap_deferral_opportunity_ticks\": "
               << _sealed_mechanism_summary.alap_deferral_opportunity_ticks
               << "," << std::endl;
            fd << "        \"positive_slack_deferral_ticks\": "
               << _sealed_mechanism_summary.positive_slack_deferral_ticks
               << "," << std::endl;
            fd << "        \"st_charging_opportunity_ticks\": "
               << _sealed_mechanism_summary.st_charging_opportunity_ticks
               << "," << std::endl;
            fd << "        \"st_slack_charging_wait_ticks\": "
               << _sealed_mechanism_summary.st_slack_charging_wait_ticks
               << std::endl;
        } else {
            fd << std::endl;
        }
        fd << "    }," << std::endl;
        fd << "    \"energy_summary\": {" << std::endl;
        fd << "        \"offered_energy_j\": "
           << exactDoubleString(_sealed_energy_summary.offered_energy_j)
           << "," << std::endl;
        fd << "        \"credited_energy_j\": "
           << exactDoubleString(_sealed_energy_summary.credited_energy_j)
           << "," << std::endl;
        fd << "        \"clipped_energy_j\": "
           << exactDoubleString(_sealed_energy_summary.clipped_energy_j)
           << "," << std::endl;
        fd << "        \"consumed_energy_j\": "
           << exactDoubleString(_sealed_energy_summary.consumed_energy_j)
           << "," << std::endl;
        fd << "        \"battery_min_j\": "
           << exactDoubleString(_sealed_energy_summary.battery_min_j)
           << "," << std::endl;
        fd << "        \"battery_max_j\": "
           << exactDoubleString(_sealed_energy_summary.battery_max_j)
           << "," << std::endl;
        fd << "        \"battery_final_j\": "
           << exactDoubleString(_sealed_energy_summary.battery_final_j)
           << "," << std::endl;
        fd << "        \"battery_empty_ticks\": "
           << _sealed_energy_summary.battery_empty_ticks << ","
           << std::endl;
        fd << "        \"battery_full_ticks\": "
           << _sealed_energy_summary.battery_full_ticks << ","
           << std::endl;
        fd << "        \"observed_energy_intervals\": "
           << _sealed_energy_summary.observed_energy_intervals
           << std::endl;
        fd << "    }," << std::endl;
        fd << "    \"per_task_summary\": [" << std::endl;
        for (std::size_t index = 0;
             index < _sealed_lifecycle_summaries.size();
             ++index) {
            const auto &metadata = _observability_task_metadata[index];
            const auto &summary = _sealed_lifecycle_summaries[index];
            fd << "        {\"task_name\": \""
               << escapeJson(metadata.task_name) << "\", ";
            fd << "\"priority_rank\": " << metadata.priority_rank << ", ";
            fd << "\"is_top4\": "
               << (metadata.isTop4() ? "true" : "false") << ", ";
            fd << "\"is_bottom6\": "
               << (metadata.isBottom6() ? "true" : "false") << ", ";
            fd << "\"released_jobs\": " << summary.released_jobs << ", ";
            if (_observability_summary_contract_version ==
                B4_OBSERVABILITY_SUMMARY_CONTRACT_VERSION_V2) {
                fd << "\"adjudicable_jobs\": "
                   << summary.adjudicable_jobs << ", ";
            }
            fd << "\"completed_jobs\": " << summary.completed_jobs << ", ";
            fd << "\"terminated_jobs\": " << summary.terminated_jobs << ", ";
            fd << "\"deadline_miss_jobs\": "
               << summary.deadline_miss_jobs << ", ";
            fd << "\"unfinished_at_horizon_jobs\": "
               << summary.unfinished_at_horizon_jobs << ", ";
            fd << "\"executed_core_ticks\": "
               << summary.executed_core_ticks << ", ";
            fd << "\"completed_response_time_count\": "
               << summary.completed_response_time_count << ", ";
            fd << "\"completed_response_time_sum_ms\": "
               << summary.completed_response_time_sum_ms << ", ";
            fd << "\"completed_response_time_max_ms\": "
               << summary.completed_response_time_max_ms << "}";
            if (index + 1 != _sealed_lifecycle_summaries.size()) {
                fd << ",";
            }
            fd << std::endl;
        }
        fd << "    ]," << std::endl;
    }

    void JSONTrace::observeDecision(const DecisionRecord &record) {
        ensureCurrentRun();
        if (_observability_summary_state !=
            ObservabilitySummaryState::Enabled) {
            throw std::logic_error(
                _observability_summary_state ==
                        ObservabilitySummaryState::Finalized
                    ? "observability summaries have already been finalized"
                    : "observability summaries have not been enabled");
        }
        _mechanism_summary.observe(record);
    }

    std::string JSONTrace::escapeJson(const std::string &value) {
        std::ostringstream out;
        for (char c : value) {
            switch (c) {
                case '"':
                    out << "\\\"";
                    break;
                case '\\':
                    out << "\\\\";
                    break;
                case '\b':
                    out << "\\b";
                    break;
                case '\f':
                    out << "\\f";
                    break;
                case '\n':
                    out << "\\n";
                    break;
                case '\r':
                    out << "\\r";
                    break;
                case '\t':
                    out << "\\t";
                    break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        out << "\\u" << std::hex << std::setw(4)
                            << std::setfill('0')
                            << static_cast<unsigned int>(
                                   static_cast<unsigned char>(c))
                            << std::dec << std::setfill(' ');
                        break;
                    }
                    out << c;
                    break;
            }
        }
        return out.str();
    }

    void JSONTrace::writeSchedulerJob(const SchedulerTraceJob &job) {
        fd << "{";
        fd << "\"task_name\": \"" << escapeJson(job.task_name) << "\"";
        fd << ", \"arrival_time\": " << job.arrival_time;
        fd << ", \"priority\": " << job.priority;
        fd << ", \"ready_order\": " << job.ready_order;
        fd << ", \"task_unit_energy_mJ\": " << job.task_unit_energy_mJ;
        fd << ", \"task_unit_energy_mJ_exact\": \""
           << exactDoubleString(job.task_unit_energy_mJ) << "\"";
        fd << ", \"remaining_time_ms\": " << job.remaining_time_ms;
        fd << ", \"absolute_deadline\": " << job.absolute_deadline;
        fd << "}";
    }

    void JSONTrace::writeSchedulerJobArray(const std::vector<SchedulerTraceJob> &jobs) {
        fd << "[";
        for (std::size_t i = 0; i < jobs.size(); ++i) {
            if (i > 0) {
                fd << ", ";
            }
            writeSchedulerJob(jobs[i]);
        }
        fd << "]";
    }

    void JSONTrace::logSchedulerDecision(
        const std::string &scheduler,
        double available_energy_mJ,
        const std::vector<SchedulerTraceJob> &ready_jobs,
        const std::vector<SchedulerTraceJob> &selected_jobs,
        const std::string &decision_reason,
        std::optional<std::size_t> energy_comparison_count) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"scheduler_decision\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        fd << "\"available_energy_mJ\": " << available_energy_mJ << ", ";
        fd << "\"available_energy_mJ_exact\": \""
           << exactDoubleString(available_energy_mJ) << "\", ";
        fd << "\"ready_jobs\": ";
        writeSchedulerJobArray(ready_jobs);
        fd << ", \"selected_jobs\": ";
        writeSchedulerJobArray(selected_jobs);
        fd << ", \"decision_reason\": \"" << escapeJson(decision_reason) << "\"";
        if (energy_comparison_count) {
            fd << ", \"energy_comparison_count\": " << *energy_comparison_count;
        }
        fd << "}";
    }

    void JSONTrace::logEnergyBlock(
        const std::string &scheduler,
        const SchedulerTraceJob &blocked_task,
        double available_energy_mJ) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"energy_block\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        fd << "\"blocked_task\": \"" << escapeJson(blocked_task.task_name) << "\", ";
        fd << "\"blocked_task_unit_energy_mJ\": "
           << blocked_task.task_unit_energy_mJ << ", ";
        fd << "\"available_energy_mJ\": " << available_energy_mJ << ", ";
        fd << "\"reason\": \"highest_priority_energy_insufficient\"";
        fd << "}";
    }

    void JSONTrace::logNonBlockBypass(
        const std::string &scheduler,
        const SchedulerTraceJob &blocked_higher_priority_task,
        const SchedulerTraceJob &bypassed_task,
        double available_energy_mJ) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"nonblock_bypass\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        fd << "\"blocked_higher_priority_task\": \""
           << escapeJson(blocked_higher_priority_task.task_name) << "\", ";
        fd << "\"bypassed_task\": \"" << escapeJson(bypassed_task.task_name) << "\", ";
        fd << "\"blocked_task_unit_energy_mJ\": "
           << blocked_higher_priority_task.task_unit_energy_mJ << ", ";
        fd << "\"bypassed_task_unit_energy_mJ\": "
           << bypassed_task.task_unit_energy_mJ << ", ";
        fd << "\"available_energy_mJ\": " << available_energy_mJ << ", ";
        fd << "\"reason\": \"lower_priority_bypass_due_to_energy\"";
        fd << "}";
    }

    void JSONTrace::logSyncBatchBlock(
        const std::string &scheduler,
        const std::vector<SchedulerTraceJob> &batch_tasks,
        double batch_required_energy_mJ,
        double available_energy_mJ,
        bool feasible_subset_exists) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"sync_batch_block\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        fd << "\"batch_tasks\": ";
        writeSchedulerJobArray(batch_tasks);
        fd << ", \"batch_required_energy_mJ\": " << batch_required_energy_mJ;
        fd << ", \"batch_required_energy_mJ_exact\": \""
           << exactDoubleString(batch_required_energy_mJ) << "\"";
        fd << ", \"available_energy_mJ\": " << available_energy_mJ;
        fd << ", \"available_energy_mJ_exact\": \""
           << exactDoubleString(available_energy_mJ) << "\"";
        fd << ", \"feasible_subset_exists\": "
           << (feasible_subset_exists ? "true" : "false");
        fd << ", \"reason\": \"sync_batch_energy_insufficient\"";
        fd << "}";
    }

    void JSONTrace::logSyncBatchCandidateWait(
        const std::string &scheduler,
        const std::vector<SchedulerTraceJob> &active_top_m_tasks,
        const std::vector<SchedulerTraceJob> &continuation_tasks,
        const std::vector<SchedulerTraceJob> &new_candidate_tasks,
        const std::vector<SchedulerTraceJob> &selected_tasks,
        double active_top_m_required_energy_mJ,
        double continuation_required_energy_mJ,
        double new_candidate_required_energy_mJ,
        double available_energy_before_decision_mJ,
        double residual_energy_after_continuation_reservation_mJ,
        bool whole_active_top_m_affordable,
        bool all_new_candidates_affordable_after_continuation,
        bool feasible_new_candidate_subset_exists,
        double native_affordability_epsilon_mJ) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"sync_batch_candidate_wait\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        fd << "\"reason\": "
           << "\"continuation_preserved_new_candidate_batch_energy_insufficient\", ";
        fd << "\"active_top_m_tasks\": ";
        writeSchedulerJobArray(active_top_m_tasks);
        fd << ", \"continuation_tasks\": ";
        writeSchedulerJobArray(continuation_tasks);
        fd << ", \"new_candidate_tasks\": ";
        writeSchedulerJobArray(new_candidate_tasks);
        fd << ", \"selected_tasks\": ";
        writeSchedulerJobArray(selected_tasks);
        fd << ", \"active_top_m_count\": " << active_top_m_tasks.size();
        fd << ", \"continuation_count\": " << continuation_tasks.size();
        fd << ", \"new_candidate_count\": " << new_candidate_tasks.size();
        fd << ", \"selected_count\": " << selected_tasks.size();
        fd << ", \"active_top_m_required_energy_mJ\": "
           << active_top_m_required_energy_mJ;
        fd << ", \"active_top_m_required_energy_mJ_exact\": \""
           << exactDoubleString(active_top_m_required_energy_mJ) << "\"";
        fd << ", \"continuation_required_energy_mJ\": "
           << continuation_required_energy_mJ;
        fd << ", \"continuation_required_energy_mJ_exact\": \""
           << exactDoubleString(continuation_required_energy_mJ) << "\"";
        fd << ", \"new_candidate_required_energy_mJ\": "
           << new_candidate_required_energy_mJ;
        fd << ", \"new_candidate_required_energy_mJ_exact\": \""
           << exactDoubleString(new_candidate_required_energy_mJ) << "\"";
        fd << ", \"available_energy_before_decision_mJ\": "
           << available_energy_before_decision_mJ;
        fd << ", \"available_energy_before_decision_mJ_exact\": \""
           << exactDoubleString(available_energy_before_decision_mJ) << "\"";
        fd << ", \"residual_energy_after_continuation_reservation_mJ\": "
           << residual_energy_after_continuation_reservation_mJ;
        fd << ", \"residual_energy_after_continuation_reservation_mJ_exact\": \""
           << exactDoubleString(
                  residual_energy_after_continuation_reservation_mJ)
           << "\"";
        fd << ", \"whole_active_top_m_affordable\": "
           << (whole_active_top_m_affordable ? "true" : "false");
        fd << ", \"all_new_candidates_affordable_after_continuation\": "
           << (all_new_candidates_affordable_after_continuation ? "true" : "false");
        fd << ", \"feasible_new_candidate_subset_exists\": "
           << (feasible_new_candidate_subset_exists ? "true" : "false");
        fd << ", \"native_affordability_epsilon_mJ\": "
           << native_affordability_epsilon_mJ;
        fd << ", \"native_affordability_epsilon_mJ_exact\": \""
           << exactDoubleString(native_affordability_epsilon_mJ) << "\"";
        fd << "}";
    }

    void JSONTrace::logSTChargeEvent(
        const std::string &event_type,
        const std::string &scheduler,
        const std::vector<SchedulerTraceJob> &blocked_jobs,
        double available_energy_mJ,
        double required_energy_mJ,
        double slack_at_begin,
        const std::string &release_reason) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"" << escapeJson(event_type) << "\", ";
        fd << "\"scheduler\": \"" << escapeJson(scheduler) << "\", ";
        if (blocked_jobs.size() == 1) {
            fd << "\"blocked_task\": \""
               << escapeJson(blocked_jobs.front().task_name) << "\", ";
        } else {
            fd << "\"blocked_group\": ";
            writeSchedulerJobArray(blocked_jobs);
            fd << ", ";
        }
        fd << "\"available_energy_mJ\": " << available_energy_mJ << ", ";
        fd << "\"required_energy_mJ\": " << required_energy_mJ << ", ";
        fd << "\"slack_at_begin\": " << slack_at_begin;
        if (!release_reason.empty()) {
            fd << ", \"release_reason\": \""
               << escapeJson(release_reason) << "\"";
        }
        fd << "}";
    }

    void JSONTrace::logB3TimingObservation(
        const B3TimingObservation &observation) {
        if (!_semantic_trace_enabled ||
            (max_time >= 0 && SIMUL.getTime() >= max_time)) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"b3_timing_observation\", ";
        fd << "\"scheduler\": \""
           << escapeJson(observation.scheduler) << "\", ";
        fd << "\"scheduler_family\": \""
           << escapeJson(observation.scheduler_family) << "\", ";
        fd << "\"blocking_policy\": \""
           << escapeJson(observation.blocking_policy) << "\", ";
        fd << "\"task_name\": \""
           << escapeJson(observation.task_name) << "\", ";
        fd << "\"task_id\": \""
           << escapeJson(observation.task_id) << "\", ";
        fd << "\"arrival_time\": " << observation.arrival_time << ", ";
        fd << "\"job_id\": \""
           << escapeJson(observation.job_id) << "\", ";
        fd << "\"remaining_time_ms\": "
           << observation.remaining_time_ms << ", ";
        fd << "\"rounded_remaining_ms\": "
           << observation.rounded_remaining_ms << ", ";
        fd << "\"absolute_deadline\": "
           << observation.absolute_deadline << ", ";
        fd << "\"scheduler_slack\": "
           << observation.scheduler_slack << ", ";
        fd << "\"ready\": " << (observation.ready ? "true" : "false")
           << ", ";
        fd << "\"timing_gate_open\": "
           << (observation.timing_gate_open ? "true" : "false") << ", ";
        fd << "\"cpu_available\": "
           << (observation.cpu_available ? "true" : "false") << ", ";
        fd << "\"continuation\": "
           << (observation.continuation ? "true" : "false") << ", ";
        fd << "\"selected\": "
           << (observation.selected ? "true" : "false") << ", ";
        fd << "\"job_required_energy_mJ\": "
           << exactDoubleString(observation.job_required_energy_mJ) << ", ";
        fd << "\"decision_required_energy_mJ\": "
           << exactDoubleString(observation.decision_required_energy_mJ)
           << ", ";
        fd << "\"available_energy_mJ\": "
           << exactDoubleString(observation.available_energy_mJ) << ", ";
        fd << "\"job_energy_affordable\": "
           << (observation.job_energy_affordable ? "true" : "false") << ", ";
        fd << "\"decision_energy_affordable\": "
           << (observation.decision_energy_affordable ? "true" : "false")
           << ", ";
        fd << "\"native_epsilon_mJ\": "
           << exactDoubleString(observation.native_epsilon_mJ) << ", ";
        fd << "\"blocking_policy_reason\": \""
           << escapeJson(observation.blocking_policy_reason) << "\", ";
        fd << "\"actual_outcome\": \""
           << escapeJson(observation.actual_outcome) << "\", ";
        fd << "\"reason_code\": \""
           << escapeJson(observation.reason_code) << "\"";
        fd << "}";
    }

    void JSONTrace::logB3ASAPDecision(
        const std::string &scheduler,
        const std::string &blocking_policy,
        double available_energy_mJ,
        std::size_t processor_count,
        const std::vector<SchedulerTraceJob> &ready_jobs,
        const std::vector<SchedulerTraceJob> &selected_jobs,
        const std::vector<SchedulerTraceJob> &continuing_jobs,
        const std::string &decision_reason) {
        if (!_semantic_trace_enabled) return;

        auto identity = [](const SchedulerTraceJob &job) {
            std::ostringstream out;
            out << job.task_name << "@" << job.arrival_time;
            return out.str();
        };
        std::set<std::string> selected;
        std::set<std::string> continuing;
        for (const auto &job : selected_jobs) selected.insert(identity(job));
        for (const auto &job : continuing_jobs) continuing.insert(identity(job));

        constexpr double epsilon_mJ = 1e-6;
        double block_prefix_mJ = 0.0;
        double sync_group_mJ = 0.0;
        double sync_continuation_mJ = 0.0;
        for (std::size_t i = 0;
             i < std::min(processor_count, ready_jobs.size()); ++i) {
            sync_group_mJ += ready_jobs[i].task_unit_energy_mJ;
            if (continuing.count(identity(ready_jobs[i])) > 0) {
                sync_continuation_mJ += ready_jobs[i].task_unit_energy_mJ;
            }
        }

        bool nonblock_block_seen = false;
        double nonblock_remaining_energy_mJ = available_energy_mJ;
        std::size_t nonblock_selected_seen = 0;
        for (std::size_t i = 0; i < ready_jobs.size(); ++i) {
            const SchedulerTraceJob &job = ready_jobs[i];
            const std::string key = identity(job);
            const bool is_selected = selected.count(key) > 0;
            const bool is_continuing = continuing.count(key) > 0;
            const bool cpu_available = blocking_policy == "NONBLOCK"
                ? (is_selected || is_continuing ||
                   nonblock_selected_seen < processor_count)
                : (is_selected || is_continuing || i < processor_count);

            double decision_required_mJ = job.task_unit_energy_mJ;
            if (blocking_policy == "BLOCK") {
                block_prefix_mJ += job.task_unit_energy_mJ;
                decision_required_mJ = block_prefix_mJ;
            } else if (blocking_policy == "SYNC") {
                const bool partial_continuation =
                    is_continuing && selected_jobs.size() <
                        std::min(processor_count, ready_jobs.size());
                decision_required_mJ = partial_continuation
                    ? sync_continuation_mJ : sync_group_mJ;
            }

            const bool job_affordable = available_energy_mJ + epsilon_mJ >=
                job.task_unit_energy_mJ;
            const double decision_available_mJ = blocking_policy == "NONBLOCK"
                ? nonblock_remaining_energy_mJ : available_energy_mJ;
            const bool decision_affordable = decision_available_mJ +
                epsilon_mJ >= decision_required_mJ;

            std::string policy_reason = "NONE";
            if (!cpu_available) {
                policy_reason = "CPU_CAPACITY";
            } else if (blocking_policy == "SYNC" &&
                       decision_reason == "sync_batch_energy_insufficient" &&
                       !is_selected) {
                policy_reason = "SYNC_ATOMIC_BATCH_WAIT";
            } else if (blocking_policy == "NONBLOCK") {
                if (!is_selected && !decision_affordable) {
                    policy_reason = "ENERGY_INSUFFICIENT";
                    nonblock_block_seen = true;
                } else if (is_selected && nonblock_block_seen) {
                    policy_reason = "NONBLOCK_BYPASS";
                } else if (!is_selected) {
                    policy_reason = "HIGHER_PRIORITY";
                }
            } else if (blocking_policy == "BLOCK" && !is_selected) {
                policy_reason = decision_affordable
                    ? "HIGHER_PRIORITY" : "BLOCK_HEAD_OF_LINE";
            } else if (!is_selected) {
                policy_reason = decision_affordable
                    ? "HIGHER_PRIORITY" : "ENERGY_INSUFFICIENT";
            }

            if (blocking_policy == "NONBLOCK" && is_selected) {
                nonblock_remaining_energy_mJ -= job.task_unit_energy_mJ;
                ++nonblock_selected_seen;
            }

            const double rounded_remaining =
                std::ceil(job.remaining_time_ms);
            B3TimingObservation observation{
                scheduler,
                "ASAP",
                blocking_policy,
                job.task_name,
                job.task_name,
                job.arrival_time,
                key,
                job.remaining_time_ms,
                rounded_remaining,
                job.absolute_deadline,
                job.absolute_deadline - rounded_remaining -
                    static_cast<double>(SIMUL.getTime()),
                true,
                true,
                cpu_available,
                is_continuing,
                is_selected,
                job.task_unit_energy_mJ,
                decision_required_mJ,
                available_energy_mJ,
                job_affordable,
                decision_affordable,
                epsilon_mJ,
                policy_reason,
                is_selected
                    ? (is_continuing ? "CONTINUE_SELECTED"
                                     : "DISPATCH_SELECTED")
                    : "BLOCKED",
                decision_reason,
            };
            logB3TimingObservation(observation);
        }
    }

    void JSONTrace::logB3ALAPDecision(
        const std::string &scheduler,
        const std::string &blocking_policy,
        double available_energy_mJ,
        std::size_t processor_count,
        const std::vector<SchedulerTraceJob> &ready_jobs,
        const std::vector<SchedulerTraceJob> &urgent_jobs,
        const std::vector<SchedulerTraceJob> &selected_jobs,
        const std::vector<SchedulerTraceJob> &continuing_jobs,
        const std::string &decision_reason) {
        if (!_semantic_trace_enabled) return;

        auto identity = [](const SchedulerTraceJob &job) {
            std::ostringstream out;
            out << job.task_name << "@" << job.arrival_time;
            return out.str();
        };
        std::set<std::string> urgent;
        std::set<std::string> selected;
        std::set<std::string> continuing;
        for (const auto &job : urgent_jobs) urgent.insert(identity(job));
        for (const auto &job : selected_jobs) selected.insert(identity(job));
        for (const auto &job : continuing_jobs) continuing.insert(identity(job));

        constexpr double epsilon_mJ = 1e-6;
        double urgent_group_mJ = 0.0;
        for (std::size_t i = 0;
             i < std::min(processor_count, urgent_jobs.size()); ++i) {
            urgent_group_mJ += urgent_jobs[i].task_unit_energy_mJ;
        }
        double urgent_prefix_mJ = 0.0;
        bool nonblock_block_seen = false;
        double nonblock_remaining_energy_mJ = available_energy_mJ;
        std::size_t nonblock_selected_seen = 0;
        std::size_t alap_selected_seen = 0;
        for (std::size_t i = 0; i < ready_jobs.size(); ++i) {
            const SchedulerTraceJob &job = ready_jobs[i];
            const std::string key = identity(job);
            const bool timing_gate_open = urgent.count(key) > 0;
            const bool is_selected = selected.count(key) > 0;
            const bool is_continuing = continuing.count(key) > 0;
            const bool cpu_available = is_selected || is_continuing ||
                alap_selected_seen < processor_count;

            double decision_required_mJ = job.task_unit_energy_mJ;
            if (timing_gate_open && blocking_policy == "BLOCK") {
                urgent_prefix_mJ += job.task_unit_energy_mJ;
                decision_required_mJ = urgent_prefix_mJ;
            } else if (timing_gate_open && blocking_policy == "SYNC") {
                decision_required_mJ = urgent_group_mJ;
            }
            const bool job_affordable = available_energy_mJ + epsilon_mJ >=
                job.task_unit_energy_mJ;
            const double decision_available_mJ = blocking_policy == "NONBLOCK"
                ? nonblock_remaining_energy_mJ : available_energy_mJ;
            const bool decision_affordable = decision_available_mJ +
                epsilon_mJ >= decision_required_mJ;

            std::string policy_reason = "NONE";
            if (!timing_gate_open && !is_selected && !is_continuing) {
                policy_reason = "NONE";
            } else if (!cpu_available) {
                policy_reason = "CPU_CAPACITY";
            } else if (timing_gate_open && blocking_policy == "SYNC" &&
                       !is_selected && !decision_affordable) {
                policy_reason = "SYNC_ATOMIC_BATCH_WAIT";
            } else if (timing_gate_open &&
                       blocking_policy == "NONBLOCK") {
                if (!is_selected && !decision_affordable) {
                    policy_reason = "ENERGY_INSUFFICIENT";
                    nonblock_block_seen = true;
                } else if (is_selected && nonblock_block_seen) {
                    policy_reason = "NONBLOCK_BYPASS";
                } else if (!is_selected) {
                    policy_reason = "HIGHER_PRIORITY";
                }
            } else if (timing_gate_open &&
                       blocking_policy == "BLOCK" && !is_selected) {
                policy_reason = decision_affordable
                    ? "HIGHER_PRIORITY" : "BLOCK_HEAD_OF_LINE";
            } else if (timing_gate_open && !is_selected) {
                policy_reason = decision_affordable
                    ? "HIGHER_PRIORITY" : "ENERGY_INSUFFICIENT";
            } else if (!timing_gate_open && !decision_affordable) {
                policy_reason = "ENERGY_INSUFFICIENT";
            }
            const double rounded_remaining =
                std::ceil(job.remaining_time_ms);
            const std::string outcome = is_selected
                ? (is_continuing ? "CONTINUE_SELECTED"
                                 : "DISPATCH_SELECTED")
                : (!timing_gate_open && policy_reason == "NONE"
                    ? "TIMING_DEFERRED" : "BLOCKED");
            if (blocking_policy == "NONBLOCK" && timing_gate_open &&
                is_selected) {
                nonblock_remaining_energy_mJ -= job.task_unit_energy_mJ;
                ++nonblock_selected_seen;
            }
            if (timing_gate_open && (is_selected || is_continuing)) {
                ++alap_selected_seen;
            }
            B3TimingObservation observation{
                scheduler,
                "ALAP",
                blocking_policy,
                job.task_name,
                job.task_name,
                job.arrival_time,
                key,
                job.remaining_time_ms,
                rounded_remaining,
                job.absolute_deadline,
                job.absolute_deadline - rounded_remaining -
                    static_cast<double>(SIMUL.getTime()),
                true,
                timing_gate_open,
                cpu_available,
                is_continuing,
                is_selected,
                job.task_unit_energy_mJ,
                decision_required_mJ,
                available_energy_mJ,
                job_affordable,
                decision_affordable,
                epsilon_mJ,
                policy_reason,
                outcome,
                timing_gate_open ? decision_reason
                                 : "ALAP_POSITIVE_SLACK",
            };
            logB3TimingObservation(observation);
        }
    }

    void JSONTrace::logB3STDecision(
        const std::string &scheduler,
        const std::string &blocking_policy,
        double available_energy_mJ,
        double maximum_energy_mJ,
        std::size_t processor_count,
        const std::vector<SchedulerTraceJob> &ready_jobs,
        const std::vector<SchedulerTraceJob> &selected_jobs,
        const std::vector<SchedulerTraceJob> &continuing_jobs,
        const std::vector<SchedulerTraceJob> &timing_wait_jobs,
        const std::string &decision_reason) {
        if (!_semantic_trace_enabled) return;

        auto identity = [](const SchedulerTraceJob &job) {
            std::ostringstream out;
            out << job.task_name << "@" << job.arrival_time;
            return out.str();
        };
        std::set<std::string> selected;
        std::set<std::string> continuing;
        std::set<std::string> timing_wait;
        for (const auto &job : selected_jobs) selected.insert(identity(job));
        for (const auto &job : continuing_jobs) continuing.insert(identity(job));
        for (const auto &job : timing_wait_jobs) {
            timing_wait.insert(identity(job));
        }

        constexpr double epsilon_mJ = 1e-6;
        double sync_group_mJ = 0.0;
        for (std::size_t i = 0;
             i < std::min(processor_count, ready_jobs.size()); ++i) {
            sync_group_mJ += ready_jobs[i].task_unit_energy_mJ;
        }
        double reserved_prefix_mJ = 0.0;
        bool nonblock_bypass_seen = false;
        double nonblock_remaining_energy_mJ = available_energy_mJ;
        std::size_t nonblock_selected_seen = 0;
        for (std::size_t i = 0; i < ready_jobs.size(); ++i) {
            const SchedulerTraceJob &job = ready_jobs[i];
            const std::string key = identity(job);
            const bool is_selected = selected.count(key) > 0;
            const bool is_continuing = continuing.count(key) > 0;
            const bool is_timing_wait = timing_wait.count(key) > 0;
            const bool cpu_available = blocking_policy == "NONBLOCK"
                ? (is_selected || is_continuing ||
                   nonblock_selected_seen < processor_count)
                : (is_selected || is_continuing || i < processor_count);

            double decision_required_mJ = job.task_unit_energy_mJ;
            if (is_timing_wait) {
                decision_required_mJ = maximum_energy_mJ;
            } else if (blocking_policy == "SYNC") {
                decision_required_mJ = sync_group_mJ;
            } else if (blocking_policy == "NONBLOCK") {
                decision_required_mJ = job.task_unit_energy_mJ;
            } else {
                decision_required_mJ =
                    reserved_prefix_mJ + job.task_unit_energy_mJ;
            }
            if (is_selected && blocking_policy != "NONBLOCK") {
                reserved_prefix_mJ += job.task_unit_energy_mJ;
            }

            const bool job_affordable = available_energy_mJ + epsilon_mJ >=
                job.task_unit_energy_mJ;
            const double decision_available_mJ = blocking_policy == "NONBLOCK"
                ? nonblock_remaining_energy_mJ : available_energy_mJ;
            const bool decision_affordable =
                decision_available_mJ + epsilon_mJ >= decision_required_mJ;
            const double rounded_remaining =
                std::ceil(job.remaining_time_ms);
            const double slack = job.absolute_deadline - rounded_remaining -
                static_cast<double>(SIMUL.getTime());
            const bool timing_gate_open = !is_timing_wait;

            bool lower_selected = false;
            if (blocking_policy == "NONBLOCK" && is_timing_wait) {
                for (std::size_t lower = i + 1;
                     lower < ready_jobs.size(); ++lower) {
                    if (selected.count(identity(ready_jobs[lower])) > 0) {
                        lower_selected = true;
                        break;
                    }
                }
            }

            std::string policy_reason = "NONE";
            if (blocking_policy == "NONBLOCK" && is_timing_wait &&
                lower_selected) {
                policy_reason = "NONBLOCK_BYPASS";
                nonblock_bypass_seen = true;
            } else if (blocking_policy == "NONBLOCK" && is_timing_wait) {
                policy_reason = "NONE";
            } else if (!cpu_available) {
                policy_reason = "CPU_CAPACITY";
            } else if (is_timing_wait && blocking_policy == "SYNC" &&
                       timing_wait_jobs.size() > 1) {
                policy_reason = "SYNC_ATOMIC_BATCH_WAIT";
            } else if (is_selected && blocking_policy == "NONBLOCK" &&
                       nonblock_bypass_seen) {
                policy_reason = "NONBLOCK_BYPASS";
            } else if (!is_selected && !is_timing_wait) {
                if (blocking_policy == "SYNC" && i < processor_count) {
                    policy_reason = "SYNC_ATOMIC_BATCH_WAIT";
                } else if (!decision_affordable) {
                    if (blocking_policy == "NONBLOCK") {
                        nonblock_bypass_seen = true;
                    }
                    policy_reason = blocking_policy == "BLOCK"
                        ? "BLOCK_HEAD_OF_LINE" : "ENERGY_INSUFFICIENT";
                } else {
                    policy_reason = "HIGHER_PRIORITY";
                }
            }

            const std::string outcome = is_selected
                ? (is_continuing ? "CONTINUE_SELECTED"
                                 : "DISPATCH_SELECTED")
                : (is_timing_wait ? "TIMING_DEFERRED" : "BLOCKED");
            B3TimingObservation observation{
                scheduler,
                "ST",
                blocking_policy,
                job.task_name,
                job.task_name,
                job.arrival_time,
                key,
                job.remaining_time_ms,
                rounded_remaining,
                job.absolute_deadline,
                slack,
                true,
                timing_gate_open,
                cpu_available,
                is_continuing,
                is_selected,
                job.task_unit_energy_mJ,
                decision_required_mJ,
                available_energy_mJ,
                job_affordable,
                decision_affordable,
                epsilon_mJ,
                policy_reason,
                outcome,
                decision_reason,
            };
            logB3TimingObservation(observation);
            if (blocking_policy == "NONBLOCK" &&
                (is_selected || is_continuing)) {
                nonblock_remaining_energy_mJ -= job.task_unit_energy_mJ;
                ++nonblock_selected_seen;
            }
        }
    }

    void JSONTrace::writeTaskEvent(const Task &tt,
                                   const std::string &evt_name) {
        // 检查当前时间是否超过最大时间
        if (max_time >= 0 && SIMUL.getTime() >= max_time) {
            return; // 超过最大时间，不记录此事件
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"" << escapeJson(evt_name) << "\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        // ⭐ 修复：使用getLastArrival()获取当前实例的到达时间，而不是第一次实例的到达时间
        fd << "\"arrival_time\": \"" << tt.getLastArrival() << "\"";

        // ⭐ 添加能量信息
        writeEnergyInfo();

        // ⭐ 对于scheduled和end_instance事件，添加任务能量信息
        if (evt_name == "scheduled" || evt_name == "end_instance") {
            AbsRTTask *task = const_cast<AbsRTTask*>(dynamic_cast<const AbsRTTask*>(&tt));
            writeTaskEnergyInfo(task);
        }

        fd << "}";
    }

    void JSONTrace::probe(ArrEvt &e) {
        Task &tt = *(e.getTask());
        ensureCurrentRun();
        if (shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon) {
            const auto release_time = tickValue(SIMUL.getTime());
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), release_time)) {
                _lifecycle_summary.onRelease(
                    tt.getName(), release_time);
            }
        }

        // ⭐ 修复：arrival事件应该使用当前时间作为arrival_time
        // 因为在ArrEvt触发时，task->getLastArrival()还没有更新
        if (max_time >= 0 && SIMUL.getTime() >= max_time) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"arrival\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        fd << "\"arrival_time\": \"" << SIMUL.getTime() << "\"";  // 使用当前时间

        // ⭐ 添加能量信息
        writeEnergyInfo();

        fd << "}";
    }

    void JSONTrace::probe(EndEvt &e) {
        Task &tt = *(e.getTask());
        AbsRTTask *task = dynamic_cast<AbsRTTask*>(&tt);
        ensureCurrentRun();
        if (shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon) {
            const auto release_time = tickValue(tt.getLastArrival());
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), release_time)) {
                _lifecycle_summary.onRelease(
                    tt.getName(), release_time);
            }
            _lifecycle_summary.onCompletion(
                tt.getName(),
                release_time,
                tickValue(SIMUL.getTime()));
        }

        // 检查当前时间是否超过最大时间
        if (max_time >= 0 && SIMUL.getTime() >= max_time) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"end_instance\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        fd << "\"arrival_time\": \"" << tt.getLastArrival() << "\"";

        // ⭐ 添加能量信息
        writeEnergyInfo();

        // ⭐ 添加任务能量信息
        if (task) {
            writeTaskEnergyInfo(task);

            // ⭐ 计算execution_time和task_consumed
            if (_task_start_times.find(task) != _task_start_times.end()) {
                MetaSim::Tick execution_time = SIMUL.getTime() - _task_start_times[task];
                fd << ", \"execution_time_ms\": " << execution_time;

                // ⭐ V115修复：task_consumed 必须是"该任务本身的消耗"
                // 正确公式：executed_time (ms) × task_unit_energy (mJ/ms)
                // 不能用 global_total_consumed 的差值（那包含了所有并行任务的消耗）
                if (_energy_provider) {
                    double unit_energy = _energy_provider->getTaskUnitEnergy(task);  // J/ms
                    double task_consumed = (double)execution_time * unit_energy;     // J
                    fd << ", \"task_consumed_mJ\": " << (task_consumed * 1000.0);
                }

                // 清除记录
                _task_start_times.erase(task);
                _task_start_consumed.erase(task);
            }
        }

        fd << "}";
    }

    void JSONTrace::probe(SchedEvt &e) {
        Task &tt = *(e.getTask());
        AbsRTTask *task = dynamic_cast<AbsRTTask*>(&tt);
        ensureCurrentRun();
        if (shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon) {
            const auto release_time = tickValue(tt.getLastArrival());
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), release_time)) {
                _lifecycle_summary.onRelease(
                    tt.getName(), release_time);
            }
            _lifecycle_summary.onSchedule(
                tt.getName(),
                release_time,
                tickValue(SIMUL.getTime()));
        }

        // 检查当前时间是否超过最大时间
        if (max_time >= 0 && SIMUL.getTime() >= max_time) {
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"scheduled\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        fd << "\"arrival_time\": \"" << tt.getLastArrival() << "\"";
        fd << ", \"cpu_id\": "
           << (e.getCPU() >= 0 ? std::to_string(e.getCPU()) : "null");

        // ⭐ 添加能量信息
        writeEnergyInfo();

        // ⭐ 添加任务能量信息
        if (task) {
            writeTaskEnergyInfo(task);

            // ⭐ 添加energy_sufficient字段
            // 注意：这里读取的是scheduled事件写出时的当前能量，
            // 因此它反映的是“post-schedule snapshot”，不是admission前判定点。
            if (_energy_provider) {
                double current_energy = _energy_provider->getCurrentEnergy();
                double task_unit_energy = _energy_provider->getTaskUnitEnergy(task);
                bool energy_sufficient_post_schedule = (current_energy >= task_unit_energy);
                fd << ", \"energy_sufficient\": " << (energy_sufficient_post_schedule ? "true" : "false");
                fd << ", \"energy_sufficient_post_schedule\": " << (energy_sufficient_post_schedule ? "true" : "false");
                fd << ", \"energy_snapshot_phase\": \"post_schedule\"";
            }

            // ⭐ 记录任务开始执行的时间和累计消耗
            _task_start_times[task] = SIMUL.getTime();
            if (_energy_provider) {
                _task_start_consumed[task] = _energy_provider->getTotalEnergyConsumed();
            }
        }

        fd << "}";
    }

    void JSONTrace::noteDescheduleReason(const AbsRTTask &task,
                                        const std::string &reason) {
        ensureCurrentRun();
        _pending_deschedule_reasons.insert_or_assign(
            &task, PendingDescheduleReason{
                SIMUL.getTime(), task.getLastArrival(), reason});
    }

    void JSONTrace::probe(DeschedEvt &e) {
        Task &tt = *(e.getTask());
        AbsRTTask *task = dynamic_cast<AbsRTTask*>(&tt);
        ensureCurrentRun();
        std::string suspend_reason;
        auto noted_reason = _pending_deschedule_reasons.find(task);
        if (noted_reason != _pending_deschedule_reasons.end()) {
            const auto &pending = noted_reason->second;
            if (e.getCPU() >= 0 && pending.time == SIMUL.getTime() &&
                pending.arrival == tt.getLastArrival()) {
                suspend_reason = pending.reason;
            }
            _pending_deschedule_reasons.erase(noted_reason);
        }
        if (shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon) {
            const auto release_time = tickValue(tt.getLastArrival());
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), release_time)) {
                _lifecycle_summary.onRelease(
                    tt.getName(), release_time);
            }
            _lifecycle_summary.onDeschedule(
                tt.getName(),
                release_time,
                tickValue(SIMUL.getTime()));
        }

        // 检查当前时间是否超过最大时间
        if (max_time >= 0 && SIMUL.getTime() >= max_time) {
            return;
        }

        // ⭐ V83修复：跳过已经deadline miss的任务
        // 当任务已经触发deadline miss时，不应该再记录descheduled事件
        // 因为任务已经被标记为死亡，descheduled事件在逻辑上是错误的
        if (task && _deadline_missed_tasks.find(task) != _deadline_missed_tasks.end()) {
            // 从集合中移除（因为kill事件会紧随其后）
            _deadline_missed_tasks.erase(task);
            return;
        }

        beginEvent();
        fd << "\"time\": \"" << SIMUL.getTime() << "\", ";
        fd << "\"event_type\": \"descheduled\", ";
        fd << "\"task_name\": \"" << escapeJson(tt.getName()) << "\", ";
        fd << "\"arrival_time\": \"" << tt.getLastArrival() << "\"";
        fd << ", \"cpu_id\": "
           << (e.getCPU() >= 0 ? std::to_string(e.getCPU()) : "null");

        // ⭐ 添加能量信息
        writeEnergyInfo();

        // ⭐ 添加descheduled特定信息
        if (task) {
            // 计算已执行时间
            if (_task_start_times.find(task) != _task_start_times.end()) {
                MetaSim::Tick executed_time = SIMUL.getTime() - _task_start_times[task];
                fd << ", \"executed_time_ms\": " << executed_time;

                // ⭐ 修复：基于执行时间计算部分消耗能量，而不���能量差值
                // 原因：能量差值会排除调度时预扣的初始能量（在scheduled事件中扣除的1ms）
                //       导致partial_consumed记录不准确
                // 示例：任务执行10ms，单位能耗0.42mJ/ms
                //       - 能量差值法：4.2 - 0.42 = 3.78mJ (错误！缺少1ms的能量)
                //       - 执行时间法：10 * 0.42 = 4.2mJ (正确！)
                if (_energy_provider) {
                    double task_unit_energy = _energy_provider->getTaskUnitEnergy(task);
                    double partial_consumed = double(executed_time) * task_unit_energy;
                    fd << ", \"partial_consumed_mJ\": " << (partial_consumed * 1000.0);
                }

                // 尝试获取WCET并计算剩余时间
                // 注意：这里需要从任务模型获取WCET，但我们没有直接访问权限
                // 所以这个字段可能需要调度器提供额外接口
            }

            if (_energy_provider) {
                if (suspend_reason.empty() && e.getCPU() >= 0) {
                    suspend_reason = _energy_provider->getSuspendReason(task);
                }
                _energy_provider->clearSuspendReason(task);
            }

            const char *preempted_by = "unknown";
            if (suspend_reason == "energy_depleted" ||
                suspend_reason == "insufficient_energy" ||
                suspend_reason == "early_abort_energy_depleted") {
                suspend_reason = "insufficient_energy";
                preempted_by = "energy_insufficient";
            } else if (suspend_reason == "preemption") {
                preempted_by = "higher_priority_task";
            } else if (suspend_reason.empty()) {
                suspend_reason = "unknown";
            }
            fd << ", \"preempted_by\": \"" << preempted_by << "\"";
            fd << ", \"reason\": \"" << escapeJson(suspend_reason) << "\"";

            // 清除记录（任务被下处理机）
            _task_start_times.erase(task);
            _task_start_consumed.erase(task);

            auto pending_it = _pending_forced_dline_miss.find(task);
            if (pending_it != _pending_forced_dline_miss.end()) {
                fd << "}";
                writeForcedDlineMissNow(task, pending_it->second);
                _pending_forced_dline_miss.erase(pending_it);
                return;
            }
        }

        fd << "}";
    }

    void JSONTrace::probe(DeadEvt &e) {
        ensureCurrentRun();
        Task &tt = *(e.getTask());
        const MetaSim::Tick absolute_deadline = tt.getDeadline();
        if (!tt.isActive() || SIMUL.getTime() < absolute_deadline) return;

        std::string reason = "unknown";
        if (_energy_provider) {
            reason = _energy_provider->getCurrentEnergy() < 0.001
                ? "energy_depleted"
                : "insufficient_time";
        }
        writeDeadlineMissNow(
            tt, tt.getArrival(), absolute_deadline, reason);
    }

    void JSONTrace::probe(KillEvt &e) {
        ensureCurrentRun();
        Task &tt = *(e.getTask());
        AbsRTTask *task = dynamic_cast<AbsRTTask*>(&tt);
        if (shouldAccumulateLifecycleSummary() &&
            SIMUL.getTime() <= _observability_summary_horizon) {
            const auto release_time = tickValue(tt.getLastArrival());
            if (!_lifecycle_summary.hasActiveJob(
                    tt.getName(), release_time)) {
                _lifecycle_summary.onRelease(
                    tt.getName(), release_time);
            }
            _lifecycle_summary.onKill(
                tt.getName(),
                release_time,
                tickValue(SIMUL.getTime()));
        }

        // ⭐ V109修复：在任务被kill时，清理所有相关的指针
        // 避免在JSONTrace析构时访问无效指针导致崩溃
        if (task) {
            _task_start_times.erase(task);
            _task_start_consumed.erase(task);
            _deadline_missed_tasks.erase(task);
            _pending_forced_dline_miss.erase(task);
        }

        writeTaskEvent(tt, "kill");
    }

    void JSONTrace::attachToTask(AbsRTTask &t) {
        // new Particle<ArrEvt, JSONTrace>(&t->arrEvt, this);
        // new Particle<EndEvt, JSONTrace>(&t->endEvt, this);
        // new Particle<SchedEvt, JSONTrace>(&t->schedEvt, this);
        // new Particle<DeschedEvt, JSONTrace>(&t->deschedEvt, this);
        // new Particle<DeadEvt, JSONTrace>(&t->deadEvt, this);

        Task &tt = dynamic_cast<Task &>(t);
        attach_stat(*this, tt.arrEvt);
        attach_stat(*this, tt.endEvt);
        attach_stat(*this, tt.schedEvt);
        attach_stat(*this, tt.deschedEvt);
        attach_stat(*this, tt.deadEvt);
        attach_stat(*this, tt.killEvt);
    }

    // ⭐ V58新增：强制记录dline_miss事件（用于Early Abort场景）
    // 当调度器因能量耗尽等原因主动kill任务时，DeadEvt可能不会被触发
    void JSONTrace::forceLogDlineMiss(AbsRTTask *task, const std::string &reason) {
        writeForcedDlineMissNow(task, reason);
    }

    void JSONTrace::forceLogDlineMissAfterDesched(AbsRTTask *task, const std::string &reason) {
        if (!task) return;

        // 如果任务还有正在结算的执行片段，则延迟到descheduled之后再补记
        if (_task_start_times.find(task) != _task_start_times.end()) {
            _pending_forced_dline_miss[task] = reason;
            return;
        }

        writeForcedDlineMissNow(task, reason);
    }
} // namespace RTSim
