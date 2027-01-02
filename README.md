# crayon
A thread pooling library in C++.

## Examples

Small, self-contained programs in [`examples/`](examples/) showing how to use crayon:

| Example | Shows |
| --- | --- |
| [`task_pool.cpp`](examples/task_pool.cpp) | Submitting tasks to a `TaskPool`, getting results from futures, passing references, and handling exceptions |
| [`batch_pool.cpp`](examples/batch_pool.cpp) | Running a function over a range with a `BatchPool`, in place or into a new vector, choosing chunk sizes, and handling exceptions |
| [`shared_executor.cpp`](examples/shared_executor.cpp) | A `TaskPool` and a `BatchPool` sharing the same worker threads |

Run one with `just example <name>`, for example `just example task_pool`. They are also run as tests: `just test -L example`.
