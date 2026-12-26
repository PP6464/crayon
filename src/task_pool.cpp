#include <crayon/task_pool.hpp>
#include <stdexcept>

namespace crayon {
  TaskPool::TaskPool(unsigned int n) : n_threads(n) {
    if (n == 0) {
      throw std::invalid_argument("The number of threads must be greater than 0");
    }
  }  
}
