/**
 * \file src/model/solution.cc
 * \brief Contains the \c Solution class definition
 *
 * \authors Rodrigo Alves Prado da Silva \<rodrigo.raps@gmail.com\>
 * \copyright Fluminense Federal University (UFF)
 * \copyright Computer Science Department
 * \date 2024
 *
 * This source file contains the \c Solution class definition
 */

#include <iostream>
#include <cmath>
#include <utility>  // Para std::pair
#include <algorithm>  // Para std::find_if
#include <iomanip>
#include "src/model/solution.h"

DECLARE_uint64(number_of_allocation_experiments);

namespace {

std::vector<double> FileSizes(Algorithm &algorithm) {
    std::vector<double> sizes;
    sizes.reserve(algorithm.GetFilesSize());
    for (size_t i = 0ul; i < algorithm.GetFilesSize(); ++i) {
        sizes.push_back(algorithm.GetFilePerId(i)->get_size_in_GB());
    }
    return sizes;
}

}  // namespace

/**
 * Parameterised constructor.
 *
 * @param algorithm
 */
Solution::Solution(std::shared_ptr<Algorithm> algorithm)
        : algorithm_(algorithm),
          activation_allocations_(algorithm->GetActivationSize(), std::numeric_limits<size_t>::max()),
          file_manager_(FileSizes(*algorithm), algorithm->get_storage_vet(), algorithm->get_conflict_graph()),
          activation_height_(algorithm->GetActivationSize(), -1),
          makespan_(std::numeric_limits<size_t>::max()),
          virtual_machine_cost_(std::numeric_limits<double>::max()),
          bucket_variable_cost_(std::numeric_limits<double>::max()),
          cost_(std::numeric_limits<double>::max()),
          activation_exposure_(std::numeric_limits<double>::max()),
          file_privacy_exposure_(std::numeric_limits<double>::max()),
          security_exposure_(algorithm_->get_maximum_security_and_privacy_exposure()) {
    // Initialize the allocation with the static files place information (VM or Bucket)
    for (size_t i = 0ul; i < algorithm_->GetFilesSize(); ++i) {
        auto file = algorithm_->GetFilePerId(i);
        if (auto static_file = std::dynamic_pointer_cast<StaticFile>(file)) {
            SetFileAllocation(file->get_id(), static_file->GetFirstVm());
        }
    }

    // Setting Activations Heights
    ComputeTasksHeights(algorithm->get_id_source());

    // Initialize the Activation Execution Data
    for (auto i = 0ul; i < algorithm->GetActivationSize(); ++i) {
        ActivationExecutionData aed{algorithm->GetActivationSize(), algorithm->GetVirtualMachineSize()};
        activation_execution_data_.push_back(aed);
    }

}

void Solution::PopulateExecutionAndAllocationsTimeVectors(size_t start_of_ordering) {
    for (auto index = start_of_ordering; index < ordering_.size(); index++) {
        auto activation_id = ordering_[index];
        // Initializations
        auto activation_start_time = 0ul;
        auto activation_read_time = 0ul;
        auto activation_write_time = 0ul;
        size_t activation_run_time;
        size_t finish_time;

        // Fetching some previous Activation Execution Data
        for (auto vm_id = 0ul; vm_id < algorithm_->GetVirtualMachineSize(); vm_id++) {
            auto previous_activation_id = ordering_[index - 1];
            activation_execution_data_[activation_id].set_vm_finish_time(vm_id,
                    activation_execution_data_[previous_activation_id].get_vm_finish_time(vm_id));
            activation_execution_data_[activation_id].set_vm_allocation_time(vm_id,
                    activation_execution_data_[previous_activation_id].get_vm_allocation_time(vm_id));
        }

        // Load Vm
        auto vm = algorithm_->GetVirtualMachinePerId(activation_allocations_[activation_id]);
        auto vm_id = vm->get_id();
        auto activation = algorithm_->GetActivationPerId(activation_id);

        // TODO: VM finish time and VM allocation time could be within the VM object
        // Compute Activation Start Time
        // What came latter, occupation of the VM or the previous activation finish time
        for (auto previous_activation_id: algorithm_->GetPredecessors(activation->get_id())) {
            if (previous_activation_id == algorithm_->get_id_source()) {
                activation_start_time = 0ul;
                break;
            }
            activation_start_time = std::max<size_t>(
                    activation_start_time,
                    activation_execution_data_[previous_activation_id].get_activation_finish_time());
        }
        activation_start_time = std::max<size_t>(
                activation_start_time,
                activation_execution_data_[activation_id].get_vm_finish_time(vm_id));

        // Compute Activation Read Time
        for (const auto &file: activation->get_input_files()) {
            size_t storage_id;
            auto file_id = file->get_id();

            // TODO: This should be inside the file object, something like GetStorage()
            if (auto static_file = std::dynamic_pointer_cast<StaticFile>(file)) {
                // If the file is static, get the ID of the storage where the file is stored from its definition
                storage_id = static_file->GetFirstVm();
            } else {
                // If the file is dynamic, get the ID of the storage where the file is stored from its allocation
                storage_id = file_manager_.get_file_allocation(file_id);
            }

            if (storage_id == std::numeric_limits<size_t>::max()) {
                LOG(FATAL) << "Wrong storage_id - PopulateExecutionAndAllocationsTimeVectors";
            }

            auto file_storage = algorithm_->GetStoragePerId(storage_id);

            // Ceil of File Transfer Time + File Size * lambda
            auto one_file_read_time = file->GetFileTransfer(file_storage->get_id(), vm->get_id());

            // If reading problem then terminate
            if (one_file_read_time == std::numeric_limits<size_t>::max()) {
                LOG(FATAL) << "Something is wrong with file reading";
            }

            activation_read_time += one_file_read_time;

            // If the storage is some VM (not bucket) different from the execution VM
            // Allocate the necessary VM for the reading
            if (storage_id < algorithm_->GetVirtualMachineSize() and storage_id != vm->get_id()) {
                if (activation_start_time != std::numeric_limits<size_t>::max()
                    && activation_read_time != std::numeric_limits<size_t>::max()) {
                    auto finish_read_time = activation_start_time + activation_read_time;
                    activation_execution_data_[activation_id].set_vm_allocation_time(
                            storage_id,
                            std::max<size_t>(
                                    activation_execution_data_[activation_id].get_vm_allocation_time(storage_id),
                                    finish_read_time));
                }
            }
        }

        // Compute Run time
        activation_run_time = ceil(activation->get_time() * vm->get_slowdown());

        // Compute Write Time
        auto output_files = activation->get_output_files();
        for (const auto& output_file: output_files) {
            auto output_file_id = output_file->get_id();
            auto storage_id = file_manager_.get_file_allocation(output_file_id);
            auto storage = algorithm_->GetStoragePerId(storage_id);
            auto one_file_write_time = output_file->GetFileTransfer(vm->get_id(), storage->get_id());

            // If we could not Write the output_file then terminate!
            if (one_file_write_time == std::numeric_limits<size_t>::max()) {
                LOG(FATAL) << "Something is wrong with output_file writing";
            }

            DLOG(INFO) << "output_file: " << output_file->get_name();
            DLOG(INFO) << "one_file_write_time: " << one_file_write_time;

            activation_write_time += one_file_write_time;

            // If the storage is some VM (not bucket) different from the execution VM
            // Allocate the necessary VM for the writing
            if (storage_id < algorithm_->GetVirtualMachineSize() and storage_id != vm_id) {
                if (activation_start_time != std::numeric_limits<size_t>::max()
                    && activation_read_time != std::numeric_limits<size_t>::max()
                    && activation_run_time != std::numeric_limits<size_t>::max()
                    && activation_write_time != std::numeric_limits<size_t>::max()) {
                    auto finish_write_time = activation_start_time + activation_read_time
                            + activation_run_time + activation_write_time;

                    // Need to Allocate VM until output_file is writen
                    activation_execution_data_[activation_id].set_vm_allocation_time(
                            storage_id,
                            std::max<size_t>(
                                    activation_execution_data_[activation_id].get_vm_allocation_time(storage_id),
                                    finish_write_time));
                } else {
                    LOG(FATAL) << "Something very very very wrong";
                }
            }
        }

        // Compute Finish Time
        if (activation_start_time == std::numeric_limits<size_t>::max()
            || activation_read_time == std::numeric_limits<size_t>::max()
            || activation_run_time == std::numeric_limits<size_t>::max()
            || activation_write_time == std::numeric_limits<size_t>::max()) {
            finish_time = std::numeric_limits<size_t>::max();
        } else {
            finish_time = activation_start_time + activation_read_time + activation_run_time + activation_write_time;
        }

        // TODO: This should be within the activation object and vm object
        // Update structures
        activation_execution_data_[activation_id].set_activation_finish_time(finish_time);
        activation_execution_data_[activation_id].set_vm_finish_time(vm_id, finish_time);
        activation_execution_data_[activation_id].set_vm_allocation_time(
                vm_id,
                std::max<size_t>(
                        activation_execution_data_[activation_id].get_vm_allocation_time(vm_id),
                        finish_time));


        DLOG(INFO) << "my_allocation_vm_queue[" << vm_id << "]: "
                << activation_execution_data_[activation_id].get_vm_allocation_time(vm_id);
        DLOG(INFO) << "activation_id: " << activation_id;
        DLOG(INFO) << "vm->get_id(): " << vm_id;
        DLOG(INFO) << "activation_start_time: " << activation_start_time;
        DLOG(INFO) << "activation_read_time: " << activation_read_time;
        DLOG(INFO) << "activation_run_time: " << activation_run_time;
        DLOG(INFO) << "activation_write_time: " << activation_write_time;
        DLOG(INFO) << "finish_time: " << finish_time;
    }
}

// Accumulate the Virtual Machine rent cost
double Solution::AccumulateVMCost() {
    double vm_cost = 0.0;
    for (auto i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
        auto virtual_machine = algorithm_->GetVirtualMachinePerId(i);
        auto alloc_time = static_cast<double>(activation_execution_data_[ordering_.back()].get_vm_allocation_time(i));
        vm_cost += alloc_time * virtual_machine->get_cost();  // get_cost() is per second
        DLOG(INFO) << "allocation_vm_queue_[" << i << "]: " << activation_execution_data_[ordering_.back()]
                .get_vm_allocation_time(i);
        DLOG(INFO) << "virtual_machine->get_cost(): " << virtual_machine->get_cost();
    }
    return vm_cost;
}

// Accumulate the Bucket variable cost
double Solution::AccumulateBucketCost() {
    double bucket_cost = 0.0;
    for (auto i = algorithm_->GetVirtualMachineSize(); i < algorithm_->GetStorageSize(); ++i) {
        auto storage = algorithm_->GetStoragePerId(i);

        // If the storage is not a Virtual Machine, i.e. it is a Bucket; then calculate the bucket
        // variable cost
        for (auto j = 0ul; j < algorithm_->GetFilesSize(); ++j) {
            // If the Bucket is used; then accumulate de cost and break to the next Storage
            if (file_manager_.get_file_allocation(j) == i) {
                auto file = algorithm_->GetFilePerId(j);
                bucket_cost += (storage->get_cost() * file->get_size_in_GB());
            }
        }
    }
    return bucket_cost;
}

void Solution::ComputeCost() {
    virtual_machine_cost_ = AccumulateVMCost();
    bucket_variable_cost_ = AccumulateBucketCost();
}

// Accumulate the activation exposure
double Solution::AccumulateActivationExposure() {

    double activation_exposure = 0.0;
    for (auto i = 0ul; i < algorithm_->GetActivationSize(); ++i) {

        auto activation = algorithm_->GetActivationPerId(i);
        for (auto j = 0ul; j < activation->get_requirements().size(); ++j) {

            auto virtual_machine_id = activation_allocations_[i];
            if (virtual_machine_id != std::numeric_limits<size_t>::max()) {

                auto virtual_machine = algorithm_->GetVirtualMachinePerId(virtual_machine_id);
                if (activation->GetRequirementValue(j) > virtual_machine->GetRequirementValue(j)) {

                    activation_exposure += activation->GetRequirementValue(j) - virtual_machine->GetRequirementValue(j);
                }
            }
        }
    }
    return activation_exposure;
}

// Accumulate the privacy exposure
double Solution::AccumulatePrivacyExposure() {

    double privacy_exposure = 0.0;

    privacy_exposure = static_cast<double>(file_manager_.get_file_privacy_exposure());
    DLOG(INFO) << "AccumulatePrivacyExposure privacy_exposure " << privacy_exposure;
    
    return privacy_exposure;
}

void Solution::ComputeConfidentialityExposure() {

    activation_exposure_ = 0.0;
    file_privacy_exposure_ = 0.0;

    activation_exposure_ = AccumulateActivationExposure();
    file_privacy_exposure_ = AccumulatePrivacyExposure();
}

//double Solution::fetch_makespan() { return activation_finish_time_[ordering_.back()]; }

size_t Solution::fetch_makespan() const {

    return activation_execution_data_[ordering_.back()].get_activation_finish_time();
}

double Solution::fetch_cost() const {

    return virtual_machine_cost_ + bucket_variable_cost_;
}

double Solution::fetch_confidentiality_exposure() const {

    DLOG(INFO) << "fetch_confidentiality_exposure " << activation_exposure_ << " " << file_privacy_exposure_;
    return activation_exposure_ + file_privacy_exposure_;
}

/**
 * Compute the objective value. The objective value is composed by three weighted normalized values:
 *
 * 1. makespan
 * 2. cost
 * 3. security exposure
 *
 *   \f[
 *      \mathrm{min\ \ \ \ \ \ \ }  &
 *      % makespam
 *      \alpha_t \cdot (\frac{z^T}{t_{max}}) + & \label{fo1}\\
 *      % financial cost
 *       &\alpha_b \cdot (  \sum_{j \in M} \frac{c_{j}^M z^T_{j}}{c_{max}}+ \sum_{j \in B_f} \sum_{l \in L_j} \frac{c^B_{jl} b_{jl}}{c_{max}} +
 *      \sum_{j \in B_v} \sum_{l \in L_j} \frac{c^B_{jl} q_{jl}}{c_{max}} )+ & \label{fo2}\\
 *      % security violation penalty
 *      &\alpha_s \cdot (
 *      \sum_{i \in N} \sum_{r \in R} \frac{e^{ri}}{s_{max}} +
 *      \sum_{(d_1,d_2) \in E_s} \frac{p_{d_1d_2} w_{d_1d_2}}{s_{max}}) \label{fo3} &
 *   \f]
 *
 * \retval     objective_value  The sum of the normalized values of makespan, cost and security exposure
 */
double Solution::ComputeAndFetchOF() {

    double of;
    of = algorithm_->get_alpha_time() * (static_cast<double>(makespan_) / algorithm_->get_makespan_max())
         + algorithm_->get_alpha_budget() * (cost_ / algorithm_->get_budget_max())
         + algorithm_->get_alpha_security() * (security_exposure_
                                               / algorithm_->get_maximum_security_and_privacy_exposure());
    return of;
}

double Solution::OptimizedComputeObjectiveFunction(size_t start_of_ordering) {
    DLOG(INFO) << "Compute Optimized Objective Function";

    PopulateExecutionAndAllocationsTimeVectors(start_of_ordering);
    ComputeCost();
    ComputeConfidentialityExposure();

    makespan_ = fetch_makespan();
    cost_ = fetch_cost();
    security_exposure_ = fetch_confidentiality_exposure();
    objective_value_ = ComputeAndFetchOF();

    return objective_value_;
}

/**
 *
 * @param os
 * @return
 */
std::ostream &Solution::Write(std::ostream &os) const {
    DLOG(INFO) << "Writing solution information";

    os << std::endl;
    os << "################################################################################################"
       << std::endl;
    os << algorithm_->GetName() << std::endl;
    os << "################################################################################################"
       << std::endl;
    os << "makespan_: " << makespan_ << " seconds" << std::endl;
    os << "makespan_: " << static_cast<double>(makespan_) / 60.0 << " minutes" << std::endl;
    os << "cost_: " << cost_ << std::endl;
    os << "security_exposure_: " << security_exposure_ << std::endl;
    os << "objective_value_: " << objective_value_ << std::endl;
    os << "Maximum security and privacy exposure: "
       << algorithm_->get_maximum_security_and_privacy_exposure()
       << std::endl;

    os << std::endl;
    os << "Ordering: " << std::endl;
    for (size_t i = 0ul; i < ordering_.size(); ++i) {
        os << "ordering_[" << i << "]: \t" << ordering_[i] << "\n";
    }

    os << std::endl;
    os << "Allocations and executions: " << std::endl;
    for (size_t i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
        os << "a[" << i << "]: \t" << activation_execution_data_[ordering_.back()].get_vm_allocation_time(i) << "\t";
    }

    os << std::endl;
    for (size_t i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
        os << "x[" << i << "]: \t" << activation_execution_data_[ordering_.back()].get_vm_finish_time(i) << "\t";
    }
    os << std::endl << std::endl;

    auto at = algorithm_->get_alpha_time();
    auto ac = algorithm_->get_alpha_budget();
    auto as = algorithm_->get_alpha_security();
    auto arcl = algorithm_->get_alpha_restrict_candidate_list();

    os << std::fixed << std::setprecision(6); // Define precisão e formato fixo
    os << "Alphas: " << std::endl;
    os << "| $\\alpha_{tempo}$ | $\\alpha_{custo}$ | $\\alpha_{seguran\\c{c}a}$ | $\\alpha_{ListaRestritaCandidatos}$ |" << std::endl;
    os << "|:----------------:|:----------------:|:--------------------:|:----------------------------------:|" << std::endl;
    os << "| " << at << " | " << ac << " | " << as << " | " << arcl << " |" << std::endl;

    os << std::endl;
    os << "Activations: " << std::endl;
    for (size_t i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
        std::shared_ptr<VirtualMachine> vm = algorithm_->GetVirtualMachinePerId(i);

        os << "**MV" << vm->get_id() + 1 << "**: \\" << std::endl;
        for (size_t j = 0ul; j < algorithm_->GetActivationSize(); ++j) {
            std::shared_ptr<Activation> activation = algorithm_->GetActivationPerId(j);
            size_t virtual_machine_id = activation_allocations_[j];

            if (virtual_machine_id == vm->get_id()) {
                os << activation->get_tag() << " --> ";
            }
        }
        os << "\\" << std::endl;
    }

    os << std::endl;
    os << "Files: " << std::endl;
    for (size_t i = 0ul; i < algorithm_->GetStorageSize(); ++i) {
        auto storage = algorithm_->GetStoragePerId(i);

        if (const auto s = std::dynamic_pointer_cast<VirtualMachine>(storage)) {
            os << "|**MV" << s->get_id() + 1 << "**| |" << std::endl;
        } else {
            os << "|***Bucket" << storage->get_id() - algorithm_->GetVirtualMachineSize() + 1 << "***| |" << std::endl;
        }

        for (size_t j = 0ul; j < algorithm_->GetFilesSize(); ++j) {
            auto file = algorithm_->GetFilePerId(j);
            size_t storage_id;

            if (std::shared_ptr<StaticFile> static_file = std::dynamic_pointer_cast<StaticFile>(file)) {
                storage_id = static_file->GetFirstVm();
            } else {
                storage_id = file_manager_.get_file_allocation(file->get_id());
            }

            if (storage_id == storage->get_id()) {
                os << "| | " << file->get_name() << " |\n";
            }
        }
        os << std::endl;
    }

    os << std::endl;
    os << "Activation Sequence: " << std::endl;
    for (auto task_id: ordering_) {
        os << algorithm_->GetActivationPerId(task_id)->get_tag() << " --> ";
    }
    os << std::endl;
    os << "################################################################################################"
       << std::endl;
    os << algorithm_->GetName() << std::endl;
    os << "################################################################################################"
       << std::endl;

    DLOG(INFO) << "Getting out from Solution::Write method";

    return os;
}

/**
 *
 *
 * @param file
 * @param vm
 * @param start_time
 * @param read_time
 * @param run_time
 * @param partial_write_time
 * @return
 */
size_t Solution::AllocateOneOutputFileGreedily(const std::shared_ptr<Activation> &activation,
                                               const std::shared_ptr<File>& file,
                                               const std::shared_ptr<VirtualMachine> &vm,
                                               const size_t start_time,
                                               const size_t read_time,
                                               const size_t run_time,
                                               const size_t partial_write_time) {

    DLOG(INFO) << "Computing time for Write the File[" << file->get_id() << "] into VM[" << vm->get_id() << "]";
    auto activation_id = activation->get_id();
    double partial_objective_value;
    double best_objective_value = std::numeric_limits<double>::max();
    size_t best_write_one_file_time = std::numeric_limits<size_t>::max();
    double best_security_exposure = std::numeric_limits<double>::max();
    size_t best_storage_id = std::numeric_limits<size_t>::max();

    auto available_storages = std::vector<std::shared_ptr<Storage>>(algorithm_->GetStorageSize());
    for (size_t i = 0ul; i < available_storages.size(); ++i) {
        available_storages[i] = algorithm_->GetStoragePerId(i);
    }

    // Shuffle the output files for better randomness between the solutions
    std::shuffle(available_storages.begin(), available_storages.end(), generator());

    // for all possible storage; compute the transfer time
    for (size_t i = 0ul; i < available_storages.size(); ++i) {
        auto storage = available_storages[i];
        
        // 1. Calculates the File Transfer Time
        size_t write_one_file_time;
        if (!file_manager_.CanStore(file->get_id(), storage->get_id())) {
            continue;
        }  // Hard-constraint or lack of space

        write_one_file_time = file->GetFileTransfer(vm->get_id(), storage->get_id());

        // 2. Calculates the File Contribution to the Cost
        double cost;
        double virtual_machine_cost = 0.0;
        double allocation_cost = 0.0;
        double bucket_variable_cost = 0.0;

        // Writing cost
        virtual_machine_cost += static_cast<double>(write_one_file_time) * vm->get_cost();

        // Allocation cost
        if (auto inner_vm = std::dynamic_pointer_cast<VirtualMachine>(storage)) {
            size_t total_time = start_time + read_time + run_time + partial_write_time + write_one_file_time;
            if (total_time > activation_execution_data_[activation_id].get_vm_allocation_time(inner_vm->get_id())) {
                size_t diff = total_time
                        - activation_execution_data_[activation_id].get_vm_allocation_time(inner_vm->get_id());
                allocation_cost = static_cast<double>(diff) * inner_vm->get_cost();
            }
        }

        // Storage cost
        if (storage->get_id() >= algorithm_->GetVirtualMachineSize()) {
            bucket_variable_cost += storage->get_cost() * file->get_size_in_GB();
        }

        cost = virtual_machine_cost + allocation_cost + bucket_variable_cost;

        // 3. Calculates the File Security Exposure Contribution
        double security_exposure = ComputeFileSecurityExposureContribution(storage, file);

        DLOG(INFO) << "write_one_file_time: " << write_one_file_time;
        DLOG(INFO) << "cost: " << cost;
        DLOG(INFO) << "security_exposure: " << security_exposure;

        partial_objective_value =
                algorithm_->get_alpha_time() *
                (static_cast<double>(write_one_file_time) / algorithm_->get_makespan_max())
                + algorithm_->get_alpha_budget() * (cost / algorithm_->get_budget_max())
                + algorithm_->get_alpha_security()
                  * (security_exposure / algorithm_->get_maximum_security_and_privacy_exposure());

        if (best_objective_value > partial_objective_value) {
            best_objective_value = partial_objective_value;
            best_storage_id = storage->get_id();
            best_write_one_file_time = write_one_file_time;
            best_security_exposure = security_exposure;

            if (i >= FLAGS_number_of_allocation_experiments - 1) {
                break;
            }
        }
    }

    if (best_objective_value == std::numeric_limits<double>::max()) {
        // The greedy choices made so far left no storage for this file
        if (!RelocateConflictsAndPlace(file->get_id())) {
            MarkInfeasible();
            return 0ul;
        }
        return file->GetFileTransfer(vm->get_id(), file_manager_.get_file_allocation(file->get_id()));
    }

    DLOG(INFO) << "Allocation of the output File[" << file->get_id() << "] to the Storage[" << best_storage_id << "]";

    // Allocate file
    file_manager_.set_file_allocation(file->get_id(), best_storage_id);

    // Store the file contribution to the makespan, cost and security expose
    security_exposure_ += best_security_exposure;

    if (best_storage_id < algorithm_->GetVirtualMachineSize() && best_storage_id != vm->get_id()) {
        DLOG(INFO) << "allocation_vm_queue_: " << start_time;
        DLOG(INFO) << "allocation_vm_queue_: " << read_time;
        DLOG(INFO) << "allocation_vm_queue_: " << run_time;
        DLOG(INFO) << "allocation_vm_queue_: " << partial_write_time;
        DLOG(INFO) << "allocation_vm_queue_: " << best_write_one_file_time;

        auto vm_allocation_time = activation_execution_data_[activation_id]
                .get_vm_allocation_time(best_storage_id);
        auto computed_time = start_time + read_time + run_time + partial_write_time + best_write_one_file_time;
        activation_execution_data_[activation_id].set_vm_allocation_time(best_storage_id,
                std::max(computed_time, vm_allocation_time));
        DLOG(INFO) << "allocation_vm_queue_[" << best_storage_id << "]: "
                << activation_execution_data_[activation_id].get_vm_allocation_time(best_storage_id);
    }

    return best_write_one_file_time;
}

/**
 * Calculates the initial task time and returns the maximum between:
 * 1. The longest execution time among all previous tasks.
 * 2. The execution time of all tasks scheduled on the VM.
 *
 * For each previous task
 *   \f[
 *      time = \max_{time, fitness_{previous_task_id}} time
 *   \f]
 *
 * Where:
 * \f$ time \f$ is the maximum finish time of all previous task of the task identified by \c activation_id
 * \f$ fitness_{previous_task_id}} \f$ is the finish time of the previous task
 *
 * \param[in]  activation_id Activation id for which we want to find the start time
 * \param[in]  vm_id         VM where the task will be executed
 * \retval     StartTime     The time at the task identified by \c activation_id will start executing
 */
size_t Solution::ComputeActivationStartTime(size_t activation_id, size_t vm_id) {
    DLOG(INFO) << "Compute the start time of the Activation[" << activation_id << "] at VM[" << vm_id << "]";
    size_t start_time = 0UL;

    for (auto previous_task_id: algorithm_->GetPredecessors(activation_id)) {
        auto activation_finish_time = activation_execution_data_[previous_task_id].get_activation_finish_time();
        start_time = std::max<size_t>(start_time, activation_finish_time);
    }

    DLOG(INFO) << "StartTime: " << start_time;

    return std::max<size_t>(start_time, activation_execution_data_[activation_id].get_vm_finish_time(vm_id));
}

size_t Solution::AllocateOutputFiles(const std::shared_ptr<Activation> &activation,
                                     const std::shared_ptr<VirtualMachine> &vm,
                                     const size_t start_time,
                                     const size_t read_time,
                                     const size_t run_time) {

    auto write_time = 0ul;
    auto output_files = activation->get_output_files();

    // TODO: see if this behaviour is better
    // Shuffle the output files for better randomness between the solutions
    if (output_files.size() > 1) {
        std::shuffle(output_files.begin(), output_files.end(), generator());
    }

    const auto execution_data_before_writing = activation_execution_data_[activation->get_id()];

    // For each output file Allocate the storage that impose the minor Write time
    for (auto &file: output_files) {
        if (!feasible_) {
            break;
        }
        if (file_manager_.get_file_allocation(file->get_id()) == std::numeric_limits<size_t>::max()) {
            write_time += AllocateOneOutputFileGreedily(activation, file, vm, start_time, read_time, run_time,
                                                        write_time);
        } else {
            std::shared_ptr<Storage> storage = algorithm_->GetStoragePerId(file_manager_.get_file_allocation(
                    file->get_id()));
            write_time += file->GetFileTransfer(vm->get_id(), storage->get_id());
        }
    }

    if (!feasible_ || relocated_files_) {
        return write_time;
    }

    // The random order is only for choosing the storages. The files are written in the order of the activation, the same
    // one used by PopulateExecutionAndAllocationsTimeVectors(), and that defines until when the other VMs are in use.
    auto &execution_data = activation_execution_data_[activation->get_id()];
    execution_data = execution_data_before_writing;
    auto time = start_time + read_time + run_time;
    for (const auto &file: activation->get_output_files()) {
        auto storage_id = file_manager_.get_file_allocation(file->get_id());
        time += file->GetFileTransfer(vm->get_id(), storage_id);
        if (storage_id < algorithm_->GetVirtualMachineSize() && storage_id != vm->get_id()) {
            execution_data.set_vm_allocation_time(storage_id,
                                                  std::max(time, execution_data.get_vm_allocation_time(storage_id)));
        }
    }

    return write_time;
}

size_t Solution::ComputeActivationReadTime(const std::shared_ptr<Activation> &activation,
                                           const std::shared_ptr<VirtualMachine> &vm,
                                           const size_t start_time) {
    auto activation_id = activation->get_id();
    DLOG(INFO) << "Compute Read Time of the Activation[" << activation->get_id() << "] at VM[" << vm->get_id()
               << "]";

    auto read_time = 0ul;

    for (const auto &file: activation->get_input_files()) {
        size_t storage_id;

        if (auto static_file = std::dynamic_pointer_cast<StaticFile>(file)) {
            storage_id = static_file->GetFirstVm();
        } else {
            storage_id = file_manager_.get_file_allocation(file->get_id());
        }

        if (storage_id == std::numeric_limits<size_t>::max()) {
            LOG(FATAL) << "Wrong storage_id - ComputeActivationReadTime";
        }

        std::shared_ptr<Storage> file_vm = algorithm_->GetStoragePerId(storage_id);

        auto one_file_read_time = file->GetFileTransfer(file_vm->get_id(), vm->get_id());

        if (one_file_read_time == std::numeric_limits<size_t>::max()) {
            DLOG(INFO) << "read_time: " << one_file_read_time;

            return std::numeric_limits<size_t>::max();
        } else {
            // read_time += std::ceil(one_file_read_time);
            read_time += one_file_read_time;

            if (storage_id < algorithm_->GetVirtualMachineSize() and storage_id != vm->get_id()) {
                auto allocation_time = std::max((start_time + read_time),
                        activation_execution_data_[activation_id].get_vm_allocation_time(storage_id));
                activation_execution_data_[activation_id].set_vm_allocation_time(storage_id, allocation_time);
                DLOG(INFO) << "storage_id";
                DLOG(INFO) << "allocation_vm_queue_[" << storage_id << "]: "
                        << activation_execution_data_[activation_id].get_vm_allocation_time(storage_id);
            }
        }
    }

    DLOG(INFO) << "read_time: " << read_time;

    return read_time;
}

/**
 * This method is important for calculate de makespan and to Allocate the output files into
 * Storages(VMs and Buckets)
 *
 * \param[in]  activation             Activation with which the output files will be allocated
 * \param[in]  virtual_machine  VM where the activation will be executed
 * \retval     makespan         The objective value of the solution when inserting the \c activation
 */
size_t Solution::CalculateMakespanAndAllocateOutputFiles(const std::shared_ptr<Activation> &activation,
                                                         const std::shared_ptr<VirtualMachine> &virtual_machine) {
    DLOG(INFO) << "Makespan of the allocated Activation[" << activation->get_id() << "] at VM["
               << virtual_machine->get_id() << "]";

    size_t start_time;
    size_t read_time;
    size_t run_time;
    size_t write_time;
    size_t finish_time = std::numeric_limits<size_t>::max();

    start_time = ComputeActivationStartTime(activation->get_id(), virtual_machine->get_id());
    read_time = ComputeActivationReadTime(activation, virtual_machine, start_time);
    run_time = std::ceil(activation->get_time() * virtual_machine->get_slowdown());
    write_time = AllocateOutputFiles(activation, virtual_machine, start_time, read_time, run_time);

    if (start_time != std::numeric_limits<size_t>::max()
        && read_time != std::numeric_limits<size_t>::max()
        && write_time != std::numeric_limits<size_t>::max()) {
        finish_time = start_time + read_time + run_time + write_time;
    } else {
        LOG(FATAL) << "Something is wrong!";
    }

    DLOG(INFO) << "Start time: " << start_time << ", read_time: " << read_time << ", run_time: " << run_time
               << "write_time: " << write_time << "finish_time: " << finish_time;

    return finish_time;
}

/**
 *
 *
 * @param storage
 * @param file
 * @return
 */
double Solution::ComputeFileSecurityExposureContribution(const std::shared_ptr<Storage> &storage,
                                                         const std::shared_ptr<File>& file) {
    double security_exposure;
    double privacy_exposure = 0.0;

    // Accumulate the privacy_exposure
    for (size_t i = 0ul; i < algorithm_->GetFilesSize(); ++i) {
        size_t storage1_id = file_manager_.get_file_allocation(i);
        
        if (storage1_id != std::numeric_limits<size_t>::max()
            && storage->get_id() != std::numeric_limits<size_t>::max()
            && storage1_id == storage->get_id()) {
            // int conflict_value = algorithm_->get_conflict_graph().ReturnConflict(i, file->get_id());
            int conflict_value = algorithm_->get_conflict_graph()->ReturnConflict(file->get_id(), i);

            if (conflict_value > 0) {
                DLOG(INFO) << "File[" << i << "] has conflict with File[" << file->get_id() << "]";
                privacy_exposure += conflict_value;  // Adds the penalties
            }
        }
    }

    security_exposure = privacy_exposure;

    DLOG(INFO) << "security_exposure: " << security_exposure;

    return security_exposure;
}

void Solution::MarkInfeasible() {
    feasible_ = false;
    objective_value_ = std::numeric_limits<double>::max();
}

/**
 * Store a file that no storage accepts. For each storage, starting from the one with the fewest conflicts, try to
 * relocate the dynamic files that have a hard conflict with it. Static files never move.
 *
 * @param file_id  File to be stored
 * @return         False if it was not possible, and then no file was moved
 */
bool Solution::RelocateConflictsAndPlace(size_t file_id) {
    std::vector<std::pair<size_t, std::vector<size_t>>> candidates;  // Storage and the files to be relocated

    for (size_t storage_id = 0ul; storage_id < algorithm_->GetStorageSize(); ++storage_id) {
        std::vector<size_t> blockers;
        bool movable = true;
        for (auto stored_id: file_manager_.get_stored_files(storage_id)) {
            if (algorithm_->get_conflict_graph()->ReturnConflict(file_id, stored_id) < 0) {
                movable = movable && std::dynamic_pointer_cast<DynamicFile>(algorithm_->GetFilePerId(stored_id));
                blockers.push_back(stored_id);
            }
        }
        if (movable && !blockers.empty()) {
            candidates.emplace_back(storage_id, blockers);
        }
    }
    std::stable_sort(candidates.begin(), candidates.end(), [](const auto &a, const auto &b) {
        return a.second.size() < b.second.size();
    });

    for (const auto &[storage_id, blockers]: candidates) {
        FileMoves moves;
        for (auto blocker_id: blockers) {
            // Choose the destination that adds the lowest privacy exposure
            auto best_storage_id = std::numeric_limits<size_t>::max();
            auto best_exposure = std::numeric_limits<double>::max();
            for (size_t other_id = 0ul; other_id < algorithm_->GetStorageSize(); ++other_id) {
                if (other_id == storage_id || !file_manager_.CanStore(blocker_id, other_id)) {
                    continue;
                }
                auto exposure = ComputeFileSecurityExposureContribution(algorithm_->GetStoragePerId(other_id),
                                                                        algorithm_->GetFilePerId(blocker_id));
                if (exposure < best_exposure) {
                    best_exposure = exposure;
                    best_storage_id = other_id;
                }
            }
            if (best_storage_id == std::numeric_limits<size_t>::max()
                || !file_manager_.ChangeFileAllocation(blocker_id, best_storage_id)) {
                break;
            }
            moves.emplace_back(blocker_id, storage_id);
        }
        if (moves.size() == blockers.size() && file_manager_.CanStore(file_id, storage_id)) {
            file_manager_.set_file_allocation(file_id, storage_id);
            relocated_files_ = true;
            return true;
        }
        UndoFileMoves(moves);
    }
    return false;
}

bool Solution::PlaceOutputFile(const std::shared_ptr<File> &file, size_t preferred_vm_id) {
    if (file_manager_.get_file_allocation(file->get_id()) != std::numeric_limits<size_t>::max()) {
        return true;  // A static file already has its place
    }

    auto best_storage_id = std::numeric_limits<size_t>::max();
    auto best_time = std::numeric_limits<size_t>::max();
    if (file_manager_.CanStore(file->get_id(), preferred_vm_id)) {
        best_storage_id = preferred_vm_id;
    } else {
        for (size_t storage_id = 0ul; storage_id < algorithm_->GetStorageSize(); ++storage_id) {
            auto time = file->GetFileTransfer(preferred_vm_id, storage_id);
            if (time < best_time && file_manager_.CanStore(file->get_id(), storage_id)) {
                best_time = time;
                best_storage_id = storage_id;
            }
        }
    }

    if (best_storage_id != std::numeric_limits<size_t>::max()) {
        file_manager_.set_file_allocation(file->get_id(), best_storage_id);
        return true;
    }
    if (RelocateConflictsAndPlace(file->get_id())) {
        return true;
    }
    MarkInfeasible();
    return false;
}

/**
 * Check every constraint using only the decisions of the solution: allocation of the activations, order of execution,
 * and allocation of the files. The incremental bookkeeping is compared with the result, not trusted.
 */
std::vector<std::string> Solution::Validate() const {
    std::vector<std::string> violations;
    const auto not_set = std::numeric_limits<size_t>::max();

    // Each activation is executed once, in some VM
    std::vector<size_t> position(algorithm_->GetActivationSize(), not_set);
    for (size_t i = 0ul; i < ordering_.size(); ++i) {
        if (position[ordering_[i]] != not_set) {
            violations.push_back("activation " + std::to_string(ordering_[i]) + " is scheduled more than once");
        }
        position[ordering_[i]] = i;
    }
    for (size_t i = 0ul; i < position.size(); ++i) {
        if (position[i] == not_set || activation_allocations_[i] >= algorithm_->GetVirtualMachineSize()) {
            violations.push_back("activation " + std::to_string(i) + " is not scheduled");
        }
    }
    if (!violations.empty()) {
        return violations;
    }

    // Precedence
    for (size_t i = 0ul; i < position.size(); ++i) {
        for (auto successor: algorithm_->GetSuccessors(i)) {
            if (position[i] >= position[successor]) {
                violations.push_back("activation " + std::to_string(successor) + " runs before its predecessor "
                                     + std::to_string(i));
            }
        }
    }

    // Static files do not move, and the capacity is respected
    std::vector<double> usage(algorithm_->GetStorageSize(), 0.0);
    for (size_t i = 0ul; i < algorithm_->GetFilesSize(); ++i) {
        auto file = algorithm_->GetFilePerId(i);
        auto storage_id = file_manager_.get_file_allocation(i);
        if (storage_id >= algorithm_->GetStorageSize()) {
            violations.push_back("file " + file->get_name() + " is not stored");
            return violations;
        }
        auto static_file = std::dynamic_pointer_cast<StaticFile>(file);
        if (static_file && static_file->GetFirstVm() != storage_id) {
            violations.push_back("static file " + file->get_name() + " was moved");
        }
        usage[storage_id] += file->get_size_in_GB();
    }
    for (size_t i = 0ul; i < usage.size(); ++i) {
        if (usage[i] > algorithm_->GetStoragePerId(i)->get_storage() + 1e-6) {
            violations.push_back("storage " + std::to_string(i) + " is over its capacity");
        }
    }

    // Hard conflicts
    for (size_t i = 0ul; i < algorithm_->GetFilesSize(); ++i) {
        for (size_t j = i + 1ul; j < algorithm_->GetFilesSize(); ++j) {
            if (file_manager_.get_file_allocation(i) == file_manager_.get_file_allocation(j)
                && algorithm_->get_conflict_graph()->ReturnConflict(i, j) < 0) {
                violations.push_back("files " + algorithm_->GetFilePerId(i)->get_name() + " and "
                                     + algorithm_->GetFilePerId(j)->get_name() + " have a hard conflict");
            }
        }
    }

    // The stored objective value and times match a full evaluation
    Solution copy = *this;
    auto objective_value = copy.OptimizedComputeObjectiveFunction();
    if (std::abs(objective_value - objective_value_) > 1e-9 * std::max(1.0, std::abs(objective_value))) {
        violations.emplace_back("the objective value does not match a full evaluation");
    }
    for (auto activation_id: ordering_) {
        if (copy.activation_execution_data_[activation_id].get_activation_finish_time()
            != activation_execution_data_[activation_id].get_activation_finish_time()) {
            violations.push_back("the finish time of activation " + std::to_string(activation_id) + " is stale");
        }
    }

    return violations;
}

/**
 *
 *
 * @param activation
 * @param vm
 */
void Solution::AllocateTask(const std::shared_ptr<Activation> &activation,
                            const std::shared_ptr<VirtualMachine> &vm) {
    // Allocate Activation
    activation_allocations_[activation->get_id()] = vm->get_id();
}

/**
 *
 */
void Solution::ClearOrdering() {
    ordering_.clear();
}

/**
 *
 * @param id
 */
void Solution::AddOrdering(const size_t id) {
    ordering_.push_back(id);
}

/**
 * Insert the activation in the solution and calculate its objective value.
 *
 * Calculates:
 * 1. makespan
 * 2. cost
 * 3. security exposure
 * And then, return the sum of them.
 *
 * \param[in]  activation             Activation for which we want to find the fitness
 * \param[in]  vm               VM where the activation will be executed
 * \retval     objective_value  The objective value of the solution when inserting the \c activation
 */
double Solution::ScheduleActivation(const std::shared_ptr<Activation> &activation,
                                    const std::shared_ptr<VirtualMachine> &vm) {
    DLOG(INFO) << "Begin schedule the Activation[" << activation->get_id() << "] at VM[" << vm->get_id() << "]";
    auto activation_id = activation->get_id();
    // Allocate Activation
    activation_allocations_[activation->get_id()] = vm->get_id();
    ordering_.push_back(activation->get_id());

    // Fetching some previous Activation Execution Data
    if (ordering_.size() > 1ul) {
        for (auto vm_id = 0ul; vm_id < algorithm_->GetVirtualMachineSize(); vm_id++) {
            auto previous_activation_id = ordering_[ordering_.size() - 2];
            activation_execution_data_[activation_id].set_vm_finish_time(vm_id,
                    activation_execution_data_[previous_activation_id].get_vm_finish_time(vm_id));
            activation_execution_data_[activation_id].set_vm_allocation_time(vm_id,
                    activation_execution_data_[previous_activation_id].get_vm_allocation_time(vm_id));
        }
    }

    // 1. Calculates the finish_time
    size_t finish_time = CalculateMakespanAndAllocateOutputFiles(activation, vm);

    if (!feasible_) {
        return objective_value_;
    }

    // Relocating files changes the times of activations that were already scheduled
    if (relocated_files_) {
        relocated_files_ = false;
        return OptimizedComputeObjectiveFunction();
    }

    // Update auxiliary structures (queue_ and activation_finish_time_)
    // This update is important for the cost calculation
//    activation_finish_time_[activation->get_id()] = finish_time;
//    vm_finish_time_[vm->get_id()] = finish_time;
//    vm_allocation_time_[vm->get_id()] = std::max<size_t>(finish_time, vm_allocation_time_[vm->get_id()]);
//    DLOG(INFO) << "vm->get_id()";
//    DLOG(INFO) << "allocation_vm_queue_[" << vm->get_id() << "]: " << vm_allocation_time_[vm->get_id()];
//    makespan_ = activation_finish_time_[ordering_.back()];

    activation_execution_data_[activation_id].set_activation_finish_time(finish_time);
    activation_execution_data_[activation_id].set_vm_finish_time(vm->get_id(), finish_time);
    auto allocation_time = activation_execution_data_[activation_id].get_vm_allocation_time(vm->get_id());
    activation_execution_data_[activation_id].set_vm_allocation_time(vm->get_id(),
            std::max<size_t>(finish_time, allocation_time));
    DLOG(INFO) << "vm->get_id()";
    DLOG(INFO) << "allocation_vm_queue_[" << vm->get_id() << "]: "
            << activation_execution_data_[activation_id].get_vm_allocation_time(vm->get_id());
    makespan_ = activation_execution_data_[activation_id].get_activation_finish_time();

    // 2. Calculates the cost contribution of the activation execution at the virtual machine
    DLOG(INFO) << "Calculates the cost contribution of the Virtual Machine Cost of the scheduled activation";
    double virtual_machine_cost = 0.0;
    double bucket_variable_cost = 0.0;

    // Accumulate the Virtual Machine cost
//    for (size_t i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
//        std::shared_ptr<VirtualMachine> virtual_machine = algorithm_->GetVirtualMachinePerId(i);
//        virtual_machine_cost += static_cast<double>(vm_allocation_time_[virtual_machine->get_id()])
//                                * virtual_machine->get_cost();
//        DLOG(INFO) << "allocation_vm_queue_[virtual_machine->get_id()]: "
//                   << vm_allocation_time_[virtual_machine->get_id()];
//        DLOG(INFO) << "virtual_machine->get_cost(): " << virtual_machine->get_cost();
//    }
    for (size_t i = 0ul; i < algorithm_->GetVirtualMachineSize(); ++i) {
        std::shared_ptr<VirtualMachine> virtual_machine = algorithm_->GetVirtualMachinePerId(i);
        auto vm_allocation_time = activation_execution_data_[activation_id].get_vm_allocation_time(
                virtual_machine->get_id());
        auto alloc_time = static_cast<double>(vm_allocation_time);
        virtual_machine_cost += alloc_time * virtual_machine->get_cost();  // get_cost() is per second

        DLOG(INFO) << "allocation_vm_queue_[virtual_machine->get_id()]: "
                   << activation_execution_data_[activation_id].get_vm_allocation_time(virtual_machine->get_id());
        DLOG(INFO) << "virtual_machine->get_cost(): " << virtual_machine->get_cost();
    }

    // Accumulate the Bucket variable cost
    for (size_t i = algorithm_->GetVirtualMachineSize(); i < algorithm_->GetStorageSize(); ++i) {
        std::shared_ptr<Storage> storage = algorithm_->GetStoragePerId(i);

        // If the storage is not a Virtual Machine, i.e. it is a Bucket; then calculate the bucket
        // variable cost
        for (size_t j = 0ul; j < algorithm_->GetFilesSize(); ++j) {
            // If the Bucket is used; then accumulate de cost and break to the next Storage
            if (file_manager_.get_file_allocation(j) == storage->get_id()) {
                std::shared_ptr<File> file = algorithm_->GetFilePerId(j);
                bucket_variable_cost += (storage->get_cost() * file->get_size_in_GB());
                DLOG(INFO) << "storage->get_cost(): " << storage->get_cost();
                DLOG(INFO) << "file->get_size_in_GB(): " << file->get_size_in_GB();
            }
        }
    }
    cost_ = virtual_machine_cost + bucket_variable_cost;

    // 3. Calculates the security exposure
    DLOG(INFO) << "Accumulate the activation Exposure of the scheduled activation";

    // Accumulate the activation exposure
//    for (size_t j = 0; j < activation->get_requirements().size(); ++j) {
//        size_t virtual_machine_id = activation_allocations_[activation->get_id()];
//
//        // If the activation is allocated
//        if (virtual_machine_id != std::numeric_limits<size_t>::max()) {
//            std::shared_ptr<VirtualMachine> virtual_machine = algorithm_->GetVirtualMachinePerId(virtual_machine_id);
//
//            if (activation->GetRequirementValue(j) > virtual_machine->GetRequirementValue(j)) {
//                security_exposure_ += activation->GetRequirementValue(j) - virtual_machine->GetRequirementValue(j);
//            }
//        }
//    }

    ComputeConfidentialityExposure();

    security_exposure_ = fetch_confidentiality_exposure();

    // If solution is unfeasible return size_t max
    if (makespan_ == std::numeric_limits<size_t>::max()
        || cost_ == std::numeric_limits<double>::max()
        || security_exposure_ == std::numeric_limits<double>::max()) {
        objective_value_ = std::numeric_limits<double>::max();
    } else { // o.w. return O.F.
        objective_value_ =
                algorithm_->get_alpha_time() * (static_cast<double>(makespan_) / algorithm_->get_makespan_max())
                + algorithm_->get_alpha_budget() * (cost_ / algorithm_->get_budget_max())
                + algorithm_->get_alpha_security() * (security_exposure_
                                                      / algorithm_->get_maximum_security_and_privacy_exposure());
    }

    DLOG(INFO) << "Makespan " << makespan_ << ", cost " << cost_ << ", security " << security_exposure_ << ", o.f. "
               << objective_value_;

    return objective_value_;
}

#pragma clang diagnostic push
#pragma ide diagnostic ignored "misc-no-recursion"

/**
 *
 *
 * @param node
 *
 * @return
 */
int Solution::ComputeTasksHeights(size_t node) {
    int min = std::numeric_limits<int>::max();
    if (activation_height_[node] != -1)
        return activation_height_[node];
    if (node != algorithm_->get_id_target()) {
        for (auto i: algorithm_->GetSuccessors(node)) {
            int value = ComputeTasksHeights(i);
            min = std::min(value, min);
        }
    } else {
        activation_height_[node] = algorithm_->get_height()[node];
        return activation_height_[node];
    }
    std::uniform_int_distribution<> dis(algorithm_->get_height()[node], min - 1);
    activation_height_[node] = dis(generator());
    return activation_height_[node];
}

#pragma clang diagnostic pop

void Solution::MoveFilesOfActivation(size_t activation_id, size_t from_vm, size_t to_vm, FileMoves &moves) {
    auto activation = algorithm_->GetActivationPerId(activation_id);

    auto move = [&](const std::vector<std::shared_ptr<File>> &files) {
        for (const auto &file: files) {
            auto file_id = file->get_id();
            auto already_moved = std::any_of(moves.begin(), moves.end(), [file_id](const auto &my_move) {
                return my_move.first == file_id;
            });
            if (std::dynamic_pointer_cast<DynamicFile>(file)
                && !already_moved
                && file_manager_.get_file_allocation(file_id) == from_vm
                && file_manager_.ChangeFileAllocation(file_id, to_vm)) {
                moves.emplace_back(file_id, from_vm);
            }
        }
    };

    move(activation->get_input_files());
    move(activation->get_output_files());
}

void Solution::UndoFileMoves(FileMoves &moves) {
    // The reverse order only goes through states that already were valid
    while (!moves.empty()) {
        auto [file_id, storage_id] = moves.back();
        if (!file_manager_.ChangeFileAllocation(file_id, storage_id)) {
            LOG(FATAL) << "Makes no sense, file should be able to move back";
        }
        moves.pop_back();
    }
}

/**
 * N1 - Swap-vm
 * For each pair of Activations (i, j), if them both are not assigned to the same VM, swap VMs and recompute O.F.
 * If better O.F. keep it, o.w. undo the swapping.
 * @return True if the solution was improved
 */
bool Solution::localSearchN1() {
    DLOG(INFO) << "Executing localSearchN1 local search ...";
    const double best_known_of = objective_value_;
    for (auto i = 1ul; i < algorithm_->GetActivationSize() - 2ul; i++) {
        for (auto j = i + 2ul; j < algorithm_->GetActivationSize() - 1ul; j++) {
            auto i_vm = activation_allocations_[i];
            auto j_vm = activation_allocations_[j];
            if (i_vm != j_vm) {
                FileMoves moves;
                std::swap(activation_allocations_[i], activation_allocations_[j]);
                MoveFilesOfActivation(i, i_vm, j_vm, moves);
                MoveFilesOfActivation(j, j_vm, i_vm, moves);
                if (OptimizedComputeObjectiveFunction() < best_known_of) {
                    DLOG(INFO) << "... localSearchN1 : " << objective_value_ << " < " << best_known_of;
                    return true;
                }
                UndoFileMoves(moves);
                std::swap(activation_allocations_[i], activation_allocations_[j]);
            }
        }
    }
    OptimizedComputeObjectiveFunction();  // Discard the values of the last rejected move
    DLOG(INFO) << "... ending localSearchN1 local search";
    return false;
}

/**
 * N2 - Swap position
 *
 * Only swaps inside a run of activations with the same height, which have no precedence between them.
 *
 * @return True if the solution was improved
 */
bool Solution::localSearchN2() {
    DLOG(INFO) << "Executing localSearchN2 local search ...";
    const double best_known_of = objective_value_;
    for (auto i = 1ul; i < algorithm_->GetActivationSize() - 2ul; i++) {
        for (auto j = i + 1ul; j < algorithm_->GetActivationSize() - 1ul; j++) {
            if (activation_height_[ordering_[i]] != activation_height_[ordering_[j]]) {
                break;
            }
            std::swap(ordering_[i], ordering_[j]);
            if (OptimizedComputeObjectiveFunction() < best_known_of) {
                DLOG(INFO) << "... localSearchN2 : " << objective_value_ << " < " << best_known_of;
                return true;
            }
            std::swap(ordering_[i], ordering_[j]);
        }
    }
    OptimizedComputeObjectiveFunction();  // Discard the values of the last rejected move
    DLOG(INFO) << "... ending localSearchN2 local search";
    return false;
}

/**
 * N3 = Move-1 Element
 *
 * @return True if the solution was improved
 */
bool Solution::localSearchN3() {
    DLOG(INFO) << "Executing localSearchN3 local search ...";
    const double best_known_of = objective_value_;
    for (auto i = 1ul; i < algorithm_->GetActivationSize() - 1ul; ++i) {
        auto old_vm_id = activation_allocations_[i];
        for (auto new_vm_id = 0ul; new_vm_id < algorithm_->GetVirtualMachineSize(); new_vm_id++) {
            if (old_vm_id != new_vm_id) {
                FileMoves moves;
                activation_allocations_[i] = new_vm_id;
                MoveFilesOfActivation(i, old_vm_id, new_vm_id, moves);
                if (OptimizedComputeObjectiveFunction() < best_known_of) {
                    DLOG(INFO) << "... localSearchN3 : " << objective_value_ << " < " << best_known_of;
                    return true;
                }
                UndoFileMoves(moves);
                activation_allocations_[i] = old_vm_id;
            }
        }
    }
    OptimizedComputeObjectiveFunction();  // Discard the values of the last rejected move
    DLOG(INFO) << "... ending localSearchN3 local search";
    return false;
}
