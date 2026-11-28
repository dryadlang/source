#ifndef DRYAD_RUNTIME_INTRINSICS_H
#define DRYAD_RUNTIME_INTRINSICS_H

#include "dryad/runtime/value.h"
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <unordered_map>

namespace dryad {

enum class IoBufferMode : std::uint8_t {
    Read,
    Write
};

class MemoryManager {
private:
    struct AllocationMetadata {
        size_t size = 0;
        bool is_freed = false;
        uint8_t* data = nullptr;
    };

    // Handles are ids from a counter (never reused), mapped to their
    // allocation. Freeing removes the entry, so lookups stay O(1) and freed
    // handles are rejected. Callers that drop the lock around blocking I/O
    // keep the shared_ptr and re-check is_freed afterwards.
    static std::unordered_map<int64_t, std::shared_ptr<AllocationMetadata>> allocations;
    static int64_t next_handle;
    static std::mutex allocation_mutex;

    static std::shared_ptr<AllocationMetadata> get_metadata(int64_t handle);
    static void validate_bounds(int64_t handle, int64_t index);

public:
    // Number of live (not yet freed) allocations.
    static size_t tracked_allocations();

    static Value alloc_bytes(int64_t size);
    static Value free_bytes(int64_t handle);
    static Value realloc(int64_t handle, int64_t new_size);
    
    static Value memcpy(int64_t dest_handle, int64_t src_handle, int64_t count);
    static Value memmove(int64_t dest_handle, int64_t dest_offset,
                         int64_t src_handle, int64_t src_offset, int64_t count);
    static Value memset(int64_t handle, int64_t value, int64_t count);
    static Value buffer_get(int64_t handle, int64_t index);
    static Value buffer_set(int64_t handle, int64_t index, int64_t value);
    static Value string_to_bytes(int64_t handle, int64_t offset, const std::string& data);
    static Value bytes_to_string(int64_t handle, int64_t offset, int64_t count);
    static Value read_fd_to_buffer(int64_t fd, int64_t handle, int64_t offset, int64_t count);
    static Value write_fd_from_buffer(int64_t fd, int64_t handle, int64_t offset, int64_t count);
    static Value sendto_buffer(int64_t fd, int64_t handle, int64_t offset, int64_t count,
                               const std::string& host, int64_t port);
    static Value recvfrom_buffer(int64_t fd, int64_t handle, int64_t offset, int64_t count);
    static Value io_buffer(int64_t handle, int64_t offset, int64_t count,
                           IoBufferMode mode,
                           const std::function<ssize_t(uint8_t*, size_t)>& io);
};

class Intrinsics {
public:
    Intrinsics() = default;
    
    static void initialize();
    
    static Value syscall_read(int fd, size_t count);
    static Value syscall_write(int fd, const std::string& data);
    
    // Memory management intrinsics
    Value alloc_bytes(int64_t size);
    Value free_bytes(int64_t handle);
    Value realloc(int64_t handle, int64_t new_size);
    Value memcpy(int64_t dest_handle, int64_t src_handle, int64_t count);
    Value memmove(int64_t dest_handle, int64_t dest_offset,
                  int64_t src_handle, int64_t src_offset, int64_t count);
    Value memset(int64_t handle, int64_t value, int64_t count);
    Value buffer_get(int64_t handle, int64_t index);
    Value buffer_set(int64_t handle, int64_t index, int64_t value);
};

} // namespace dryad

#endif // DRYAD_RUNTIME_INTRINSICS_H
