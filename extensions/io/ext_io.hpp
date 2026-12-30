// ext_io.hpp - ember extension: OS I/O (console, file, path, directory, process).
//
// An ember *extension* (see extensions/README.md): a reusable addon implementing
// the full five-group OS I/O surface (docs/planning/plan_OS_IO_EXTENSIONS.md):
//   - register_console(m)  : print, println, print_i64, print_f64, read_line
//   - register_file(m)     : file_read_bytes, file_write_bytes, file_exists
//   - register_path(m)     : path_exists, path_basename, path_dirname
//   - register_dir(m)      : dir_open, dir_next, dir_close, dir_create, dir_exists
//   - register_exec(m)     : exec, exec_read_bytes
//   - register_spawn(m)    : spawn, spawn_detach, proc_status, proc_wait
//   - register_process(m)  : register_exec + register_spawn
//   - register_natives(m)  : core subset (console + file + path; preserved for
//                            backward compatibility with existing hosts)
//   - register_all(m)      : all five capability groups (console + file + path
//                            + dir + process)
//
// === SECURITY MODEL (TWO LAYERS OF DEFENSE) ===
//
//   1. REGISTRATION: the host opts in per capability group. A host that only
//      calls register_natives() never exposes directory listing or subprocess
//      execution; a host that calls register_exec() without register_spawn()
//      exposes only synchronous stdout-captured commands.
//   2. PERMISSION: by default every native in this extension is gated behind
//      its fine-grained capability bit at compile time (sema rejects calls
//      without the required bit before codegen — zero runtime cost) and
//      rejected inside @realtime functions:
//        - console : PERM_CONSOLE (print* ungated when console_free=true;
//                    read_line always requires PERM_CONSOLE)
//        - file    : PERM_FS_READ (file_read_bytes, file_exists),
//                    PERM_FS_WRITE (file_write_bytes)
//        - path    : PERM_FS_READ (path_exists, path_basename, path_dirname)
//        - dir     : PERM_FS_READ (dir_open, dir_next, dir_close, dir_exists),
//                    PERM_FS_WRITE (dir_create)
//        - process : PERM_PROCESS (exec, exec_read_bytes, spawn, spawn_detach,
//                    proc_status, proc_wait)
//      PERM_FFI remains the all-bits alias so `--ffi` grants all of them.
//
// WARNING: register_exec / register_spawn / register_process expose arbitrary
// host command execution (/bin/sh -c on POSIX, cmd.exe /c on Windows). Only
// register them in trusted hosts and grant PERM_PROCESS (or PERM_FFI) only to
// trusted modules.
//
// === BACKING-STORE ISOLATION ===
//
// Directory iterators ("dir") and subprocess handles ("proc") are 1-based
// integers indexing host-heap std::vector slot tables (never raw pointers or
// JIT pages). Invalid/closed handles return 0/-1/empty-string safely. reset()
// closes and clears all open directory and process slots.
#pragma once
#include "sema.hpp"
#include <cstdint>
#include <string>
#include <unordered_map>

namespace ember::ext_io {

// Granular per-capability sub-registrations (fine-grained PERM_* bits; print* ungated when console_free=true).
void register_console(std::unordered_map<std::string, NativeSig>& m, bool console_free = false);
void register_file(std::unordered_map<std::string, NativeSig>& m);
void register_path(std::unordered_map<std::string, NativeSig>& m);
void register_dir(std::unordered_map<std::string, NativeSig>& m);
void register_exec(std::unordered_map<std::string, NativeSig>& m);
void register_spawn(std::unordered_map<std::string, NativeSig>& m);
void register_process(std::unordered_map<std::string, NativeSig>& m);

// Core subset (console + file + path) — preserves existing host surface.
void register_natives(std::unordered_map<std::string, NativeSig>& m, bool console_free = false);

// Full OS I/O surface (console + file + path + dir + process).
void register_all(std::unordered_map<std::string, NativeSig>& m, bool console_free = false);

// Close and clear all open host-side directory and subprocess slots.
void reset();

} // namespace ember::ext_io
