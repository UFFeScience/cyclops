/**
 * \file test/solver_test.cc
 * \brief Unit tests of the model and of HEFT, with no dependency on a test framework.
 *
 * Run from the directory heuristic_and_exact_solutions, because the instances are read from input/.
 */

#include <gflags/gflags.h>
#include <glog/logging.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <string>

#include "src/common/my_random.h"
#include "src/solution/grch.h"
#include "src/solution/heft.h"

DEFINE_uint64(number_of_iteration, 100ul, "");
DEFINE_uint64(number_of_allocation_experiments, 4ul, "");
#ifdef WITH_CPLEX
DEFINE_string(cplex_output_file, "./temp/test.lp", "");
#endif

static int failures = 0;

#define EXPECT(condition) \
    do { \
        if (!(condition)) { \
            std::cerr << __FILE__ << ":" << __LINE__ << ": failed: " << #condition << std::endl; \
            ++failures; \
        } \
    } while (false)

static bool Near(double a, double b) { return std::abs(a - b) <= 1e-9 * std::max(1.0, std::abs(b)); }

template<typename T>
static std::shared_ptr<T> Load(const std::string &instance) {
    auto algorithm = std::make_shared<T>();
    algorithm->ReadInputFiles("input/tasks_and_files/" + instance + ".dag",
                              "input/clouds/heterogeneous_16_buckets.vcl",
                              "input/conflict_graph/" + instance + ".scg");
    algorithm->SetAlphas(0.3, 0.3, 0.4, 0.3);
    algorithm->CalculateMaximumSecurityAndPrivacyExposure();
    return algorithm;
}

/// Every activation in VM 0, with the files wherever they are accepted
static Solution SequentialSolution(Algorithm &algorithm) {
    Solution solution(algorithm.shared_from_this());
    std::vector<size_t> order(algorithm.GetActivationSize());
    for (size_t i = 0ul; i < order.size(); ++i) {
        order[i] = i;
    }
    auto &height = algorithm.get_height();
    std::stable_sort(order.begin(), order.end(), [&](size_t a, size_t b) { return height[a] < height[b]; });
    for (auto id: order) {
        solution.ScheduleActivation(algorithm.GetActivationPerId(id), algorithm.GetVirtualMachinePerId(0ul));
    }
    return solution;
}

/// The price in the input file is per hour, and must be divided by 3600 only once
static void TestVirtualMachineCost() {
    auto algorithm = Load<Grch>("Synthetic_005_A");
    EXPECT(Near(algorithm->GetVirtualMachinePerId(0ul)->get_cost() * 3600.0, 0.02));

    auto solution = SequentialSolution(*algorithm);
    solution.OptimizedComputeObjectiveFunction();
    // VM 0 is billed from the beginning to the end; the others, at most for the same time
    auto hours = solution.get_makespan() / 3600.0;
    EXPECT(hours > 0.0);
    EXPECT(solution.AccumulateVMCost() >= hours * 0.02 * (1.0 - 1e-9));
    EXPECT(solution.AccumulateVMCost() <= hours * (0.02 + 0.09 + 0.16 + 0.33));
}

static void TestCapacityAndHardConstraints() {
    auto conflict_graph = std::make_shared<ConflictGraph>();
    conflict_graph->Redefine(3ul);
    conflict_graph->AddConflict(0ul, 1ul, 0);  // Hard
    conflict_graph->AddConflict(1ul, 2ul, 5);  // Soft
    FileManager manager({6.0, 3.0, 5.0}, {10.0, 100.0}, conflict_graph);

    manager.set_file_allocation(0ul, 0ul);
    EXPECT(!manager.CanStore(1ul, 0ul));  // Hard conflict
    EXPECT(!manager.CanStore(2ul, 0ul));  // 6 + 5 > 10
    manager.set_file_allocation(1ul, 1ul);
    manager.set_file_allocation(2ul, 1ul);
    EXPECT(manager.get_file_privacy_exposure() == 5ul);
    EXPECT(!manager.ChangeFileAllocation(2ul, 0ul));  // Capacity
    EXPECT(manager.get_file_allocation(2ul) == 1ul);
    EXPECT(!manager.ChangeFileAllocation(1ul, 0ul));  // Hard conflict

    // The capacities in the input file are in GB, like File::get_size_in_GB()
    auto algorithm = Load<Grch>("Synthetic_005_A");
    EXPECT(Near(algorithm->GetStoragePerId(0ul)->get_storage(), 80.0));
}

static void TestHeftCosts() {
    auto heft = Load<Heft>("Montage_025");
    size_t edges_with_files = 0ul;
    size_t activations_with_static_files = 0ul;

    for (size_t i = 0ul; i < heft->GetActivationSize(); ++i) {
        // Static input files: each one of them counts, in each VM
        double static_sum = 0.0;
        for (size_t vm = 0ul; vm < heft->GetVirtualMachineSize(); ++vm) {
            double expected = 0.0;
            for (const auto &file: heft->GetActivationPerId(i)->get_input_files()) {
                if (auto static_file = std::dynamic_pointer_cast<StaticFile>(file)) {
                    expected += static_cast<double>(file->GetFileTransfer(static_file->GetFirstVm(), vm));
                }
            }
            EXPECT(Near(heft->CommunicationCostStatic(i, vm), expected));
            static_sum += expected;
        }
        activations_with_static_files += static_sum > 0.0 ? 1ul : 0ul;
        // The source writes no file, so only the static files remain in the average
        EXPECT(Near(heft->ComputeAverageCommunicationCost(heft->get_id_source(), i),
                    static_sum / static_cast<double>(heft->GetVirtualMachineSize())));

        // Dynamic files written by i and read by j
        for (auto j: heft->GetSuccessors(i)) {
            double expected = 0.0;
            for (const auto &out: heft->GetActivationPerId(i)->get_output_files()) {
                for (const auto &in: heft->GetActivationPerId(j)->get_input_files()) {
                    if (out->get_id() == in->get_id()) {
                        expected += static_cast<double>(out->GetFileTransfer(0ul, 1ul));
                    }
                }
            }
            edges_with_files += expected > 0.0 ? 1ul : 0ul;
            EXPECT(Near(heft->CommunicationCostOfDynamicFiles(i, j, 0ul, 1ul), expected));
        }
    }
    EXPECT(edges_with_files > 0ul);
    EXPECT(activations_with_static_files > 0ul);

    // Definition of the rank
    std::vector<double> cache(heft->GetActivationSize(), -1.0);
    heft->RankUpward(heft->get_id_source(), cache);
    for (size_t i = 0ul; i < heft->GetActivationSize(); ++i) {
        double expected = 0.0;
        for (auto j: heft->GetSuccessors(i)) {
            expected = std::max(expected, heft->ComputeAverageCommunicationCost(i, j) + cache[j]);
        }
        EXPECT(Near(cache[i], heft->ComputeAverageComputationCost(i) + expected));
    }
}

/// A rejected move must leave no trace, and an accepted one must leave a valid schedule
static void TestLocalSearch() {
    for (const std::string instance: {"Synthetic_005_A", "Synthetic_010_C", "Synthetic_015_C", "Montage_025"}) {
        for (unsigned seed = 1u; seed <= 5u; ++seed) {
            seed_generator(seed);
            auto algorithm = Load<Grch>(instance);
            auto solution = SequentialSolution(*algorithm);
            EXPECT(solution.is_feasible());
            for (bool improved = true; improved;) {
                auto before = solution.get_objective_value();
                improved = solution.localSearchN3() || solution.localSearchN1() || solution.localSearchN2();
                auto after = solution.get_objective_value();
                EXPECT(improved ? after < before : Near(after, before));
                // The times printed with the schedule belong to the schedule
                EXPECT(static_cast<double>(solution.fetch_makespan()) == solution.get_makespan());
                for (const auto &violation: solution.Validate()) {
                    std::cerr << instance << ", seed " << seed << ": " << violation << std::endl;
                    ++failures;
                }
            }
        }
    }
}

/// The validator must not accept just anything
static void TestValidatorDetectsViolations() {
    auto algorithm = Load<Grch>("Synthetic_010_A");
    auto solution = SequentialSolution(*algorithm);
    EXPECT(solution.Validate().empty());

    solution.ClearOrdering();
    EXPECT(!solution.Validate().empty());  // Nothing is scheduled
    for (size_t i = algorithm->GetActivationSize(); i > 0ul; --i) {
        solution.AddOrdering(i - 1ul);
    }
    EXPECT(!solution.Validate().empty());  // Wrong order
}

int main(int, char **argv) {
    google::InitGoogleLogging(argv[0]);

    TestVirtualMachineCost();
    TestCapacityAndHardConstraints();
    TestHeftCosts();
    TestLocalSearch();
    TestValidatorDetectsViolations();

    std::cout << (failures == 0 ? "All tests passed" : "There are failures") << std::endl;
    return failures == 0 ? 0 : 1;
}
