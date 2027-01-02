#pragma once
// Copies memory that may be unmapped without faulting (false if any of it is unreadable).
#include <cstddef>
#include <sys/uio.h>
#include <unistd.h>
namespace mgsv::native {
inline bool SafeReadMemory(void* dst, const void* src, size_t size) {
  iovec local{dst, size}, remote{const_cast<void*>(src), size};
  return process_vm_readv(getpid(), &local, 1, &remote, 1, 0) == ssize_t(size);
}
}  // namespace mgsv::native
