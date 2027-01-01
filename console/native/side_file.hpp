// side_file.hpp - the file beside a file: whole new bytes are written there first and then renamed over the old ones (saves, settings, the market's records). It is always a new file of this
// program: what lies under its name from before (a write that was cut off, or a link that came with a folder from somewhere else) is taken away first and never written through.
#pragma once

#if defined(__unix__) || defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <unistd.h>

namespace ember::linux_save {

inline int open_side_file(const char* path) {
    const int flags = O_WRONLY | O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC;
    int fd = ::open(path, flags, 0644);
    if (fd < 0 && errno == EEXIST && ::unlink(path) == 0) fd = ::open(path, flags, 0644);
    return fd;
}

}  // namespace ember::linux_save
#endif
