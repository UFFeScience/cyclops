# CYCLOPS

[![CI](https://github.com/UFFeScience/cyclops/actions/workflows/ci.yml/badge.svg)](https://github.com/UFFeScience/cyclops/actions/workflows/ci.yml)

CYCLOPS schedules scientific workflows in the cloud under **confidentiality constraints**. Given a workflow, a set of
virtual machines and buckets, and a graph of conflicts between data files, it decides:

- which virtual machine (VM) executes each activation, and in which order;
- where each data file is stored, so that files that reveal too much together are kept apart.

The schedule minimizes a weighted sum of execution time (makespan), financial cost, and security exposure.

**Contents:** [How it works](#how-it-works) · [Quick start](#quick-start) · [Running the solver](#running-the-solver) ·
[File formats](#file-formats) · [Generating conflict graphs](#generating-conflict-graphs) ·
[Batch experiments](#batch-experiments) · [Tests](#tests) · [Repository layout](#repository-layout) ·
[Limitations](#limitations)

## How it works

![Architecture of CYCLOPS](https://github.com/user-attachments/assets/7ce56bdf-5ed1-451d-9039-6c5e910b0340)

CYCLOPS has three modules:

1. **Conflict graph generator.** Reads the workflow, a directed acyclic graph (DAG) of activations, and produces the
   conflicts between its data files (steps 1 and 2). Adapt it to the confidentiality rules of your experiment.
2. **Scheduling heuristic.** Reads the cloud environment, the workflow, the conflict graph, and the security
   requirements (steps 3 to 6), and produces the scheduling plan: allocation and order of the activations, and placement
   of the files (step 7).
3. **Workflow system scheduler.** Executes the plan in the cloud (steps 8 and 9). It is the scheduler of your workflow
   system, and is not in this repository: either it accepts the plan, or you translate the plan to its format.

### Constraints and objective

| | Meaning |
|---|---|
| **Hard conflict** | The two files can never be in the same storage. |
| **Soft conflict** | The two files may share a storage, but this adds a penalty to the security exposure. |
| **Security requirements** | An activation in a VM that does not meet its requirements adds the difference to the security exposure. |
| **Capacity** | The files in a storage cannot exceed its capacity. |
| **Precedence** | An activation only starts after all its predecessors finish. |

The value to be minimized is

```
alpha_time     * makespan / maximum makespan
+ alpha_budget   * cost / maximum budget
+ alpha_security * exposure / maximum exposure
```

The maximum makespan and budget come from the workflow file, and the maximum exposure is computed from the instance.
In the heuristics the maximums only normalize the terms; they are not limits.

### Algorithms

| `--algorithm` | Description |
|---|---|
| `grasp` | GRASP metaheuristic: the construction of `grch`, followed by three local searches (move an activation, swap the VMs of two activations, swap their order). The default. |
| `grch` | Greedy randomized constructive heuristic. |
| `heft` | HEFT, the classic list scheduling algorithm, as a baseline. It ignores confidentiality when choosing VMs; files that cannot stay in the VM that writes them go to another storage. |
| `cplex` | Exact solution of the mathematical model. Needs IBM CPLEX, and is only practical for small instances. |

## Quick start

Requirements: a C++17 compiler, CMake 3.13 or newer, [glog](https://github.com/google/glog),
[gflags](https://github.com/gflags/gflags), and [Boost](https://www.boost.org) (headers only). CPLEX is optional.

```bash
# Debian, Ubuntu
sudo apt-get install cmake g++ libgoogle-glog-dev libgflags-dev libboost-dev

# macOS
brew install cmake glog gflags boost
```

Build, and schedule an example, a Montage workflow with 25 activations:

```bash
git clone https://github.com/UFFeScience/cyclops.git
cd cyclops/heuristic_and_exact_solutions

cmake -S . -B build
cmake --build build --parallel 4

./bin/wf_security_greedy.x \
  --tasks_and_files=input/tasks_and_files/Montage_025.dag \
  --cluster=input/clouds/heterogeneous_16_buckets.vcl \
  --conflict_graph=input/conflict_graph/Montage_025.scg \
  --algorithm=grasp \
  --alpha_time=0.3 --alpha_budget=0.3 --alpha_security=0.4 \
  --seed=1
```

The last line of the output is the [result](#output), similar to:

```
0.172240 116.000000 0.020429 0.067278 0.096644 14 4 0.026522 0.025247 61 0.026629 25 0.004086 25
```

That is, an objective value of 0.172, a makespan of 116 s, a cost of US$ 0.020, and 6.7% of the maximum exposure.

### Building with CPLEX

CMake enables `--algorithm=cplex` when it finds CPLEX Studio in `/opt/ibm/ILOG/CPLEX_Studio221`. For another place:

```bash
cmake -S . -B build -DCPLEX_ROOT=/path/to/CPLEX_Studio
```

The message `Exact solution (CPLEX): ON` confirms it. Use `-DWITH_CPLEX=OFF` to leave it out.

## Running the solver

| Option | Default | Description |
|---|---|---|
| `--tasks_and_files` | | Workflow file (`.dag`) |
| `--cluster` | | Cloud environment file (`.vcl`) |
| `--conflict_graph` | | Conflict graph file (`.scg`) |
| `--algorithm` | `grasp` | `grasp`, `grch`, `heft`, or `cplex` |
| `--alpha_time` | 0.4 | Weight of the makespan |
| `--alpha_budget` | 0.4 | Weight of the cost |
| `--alpha_security` | 0.2 | Weight of the security exposure |
| `--alpha_restrict_candidate_list` | 0.5 | Fraction of the candidates among which `grch` and `grasp` choose: near 0 is greedy, 1 is random |
| `--number_of_iteration` | 100 | Maximum number of iterations of `grch` and `grasp` |
| `--number_of_allocation_experiments` | 4 | Number of storages tried for each file before accepting the next improvement |
| `--seed` | 0 | Seed for repeatable results; 0 uses a different one each time |
| `--cplex_output_file` | | Where `cplex` writes the model (`.lp`) |

`grch` and `grasp` stop at the first of: `--number_of_iteration`; 10 iterations without improvement; or CPU time above
10% of the best makespan. The last one depends on the speed of the computer, so a run that reaches it may not be
repeatable even with a seed.

The options of glog are also available. Use `--logtostderr` to see the **complete schedule** (order, VM of each
activation, and storage of each file) in the terminal, or `--log_dir=<existing directory>` to choose where it is saved.

### Output

The last line has the following fields, separated by spaces:

| # | Field |
|---|---|
| 1 | Objective value |
| 2 | Makespan (seconds) |
| 3 | Cost (US$) |
| 4 | Security exposure, as a fraction of the maximum |
| 5 | Execution time of the algorithm (CPU seconds) |
| 6 | Iterations |
| 7 | Iteration of the best solution |
| 8 | Time of the best solution (CPU seconds) |
| 9–14 | Only in `grasp`: time, and number of improvements, of each local search |

Before printing the result, the heuristics check the schedule against all the constraints. If it is not valid, or if
none was found, they print the reason and exit with an error.

## File formats

The files are plain text, with fields separated by **one** space. There are examples in
[`heuristic_and_exact_solutions/input`](heuristic_and_exact_solutions/input).

### Workflow (`.dag`)

[`Synthetic_005_A.dag`](heuristic_and_exact_solutions/input/tasks_and_files/Synthetic_005_A.dag), with comments that are
not part of the format:

```
1 2 2 2 50.00 0.01      # static files, dynamic files, activations, requirements, max. makespan (s), max. budget (US$)

0 1                     # requirement: id, maximum value
1 1

file0 10 1 0            # static file: name, size (MB), number of VMs that have it, ids of these VMs
file1 10                # dynamic file: name, size (MB)
file2 10

t0 task0 10 1 1 1 1     # activation: id, name, time (s), number of input files, number of output files, requirements
file0                   #   input files
file1                   #   output files
t1 task1 15.4 1 1 1 1
file0
file2

t0 0                    # activation, number of successors, and then one successor per line
t1 0
```

Static files exist before the execution and never move. Dynamic files are written by an activation.

### Cloud environment (`.vcl`)

```
1 2                                       # providers, requirements

1 Amazon-EC2 1 30 4 16                    # id, name, period, maximum of VMs, number of VMs, number of buckets
0 m3.medium 1.53 80 4.0 0.02 1 1          # VM: type, name, slowdown, storage (GB), bandwidth (Gbps), US$/hour, requirements
...
0 Standard 51200 25.0 0.023 1 1           # bucket: type, name, storage (GB), bandwidth (Gbps), US$/GB, requirements
...
```

The execution time of an activation in a VM is its time multiplied by the slowdown. In the requirements, a higher value
protects more. The examples use two: cryptography or anonymization, and trust in the provider (GDPR).

### Conflict graph (`.scg`)

One conflict per line: two files and a value. A value of zero or less is a **hard** conflict, and a positive value is the
penalty of a **soft** conflict.

```
file0 file1 0
file1 file2 1
```

## Generating conflict graphs

[`GenerateConflictGraph`](GenerateConflictGraph) (Java 11 or newer) implements the rules of our experiments:

- files written by the same activation: hard conflict;
- files written by an activation and by its successor: soft conflict;
- files written by activations of the same level: hard conflict.

To use other rules, change [`MainConflictGraph.java`](GenerateConflictGraph/src/main/MainConflictGraph.java).

```bash
cd GenerateConflictGraph
javac -encoding ISO-8859-1 -d bin $(find src -name '*.java')

java -cp bin main.MainConflictGraph   # Input/TasksAndFiles/*.dag -> Output/ConflictGraph/*.scg
java -cp bin main.MainTasksAndFiles   # Input/TasksAndFiles/*.dag -> Output/TasksAndFiles/*.dag
```

The second program converts the workflows to the format of the solver: its input has no requirements and no maximums, and
it fills them with default values. Adjust the maximum makespan and budget of each workflow, since they normalize the
objective.

## Batch experiments

```bash
cd heuristic_and_exact_solutions
./execute-tests.sh
```

The script creates the cloud environments in `temp/clouds`, and runs the algorithms of `_algorithms_test.txt` in the
instances of `_instances_desenv.txt`, 10 times for each combination of weights. Edit these files to choose others; the
combinations of weights are in [`script/run-batch.py`](heuristic_and_exact_solutions/script/run-batch.py), which needs
Python 3.8 or newer. The results are in `output/<date>/wf_security_executions.csv`, and the schedules in `log/<date>`.

The [notebooks](heuristic_and_exact_solutions/notebooks) that draw the charts have absolute paths that must be changed.

## Tests

After the build:

```bash
cd heuristic_and_exact_solutions
ctest --test-dir build --output-on-failure   # CMake 3.20 or newer; otherwise, run ctest inside build
```

- [`test/solver_test.cc`](heuristic_and_exact_solutions/test/solver_test.cc): costs, capacity, hard conflicts, HEFT, local
  searches, and the validation of schedules.
- [`test/schedules_test.py`](heuristic_and_exact_solutions/test/schedules_test.py): runs the heuristics in the example
  instances, and checks the batch script.

Each pull request is tested on Linux and macOS, without CPLEX.

## Repository layout

| Directory | Content |
|---|---|
| [`heuristic_and_exact_solutions`](heuristic_and_exact_solutions) | Solver (C++), instances, experiments, and notebooks |
| [`GenerateConflictGraph`](GenerateConflictGraph) | Conflict graph generator (Java) |
| [`util`](util) | Notebooks to visualize workflows and input files |
| [`tablegenerator`](tablegenerator) | Tables of results |
| [`Documentation`](Documentation), [`doc`](doc) | Reference papers |

## Limitations

- The solver only reads the first provider of the cloud environment file.
- A static file with copies in many VMs is always read from the first one.
- CPU time limits the search, so fast and slow computers may find different solutions.
- The heuristics may fail to find a schedule for a feasible instance. More buckets make it easier.
