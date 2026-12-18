// ember source map - maps a line of the import-inlined text back to the
// ORIGINAL file and line (GA-DIAG-01). Header-only, standard library only, so
// debug-location work (pc->line tables, GA-DIAG-04) can reuse it unchanged.
#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace ember {

struct SourceMap {
    // files[0] is the root script's display path (as given on the command line).
    std::vector<std::string> files;
    // A run of `count` consecutive output lines that come from consecutive
    // lines of one file. Sorted by out_first; lines are 1-based.
    struct Seg { uint32_t out_first, count, file, src_first; };
    std::vector<Seg> segs;
    // Position of a failing import statement (set when resolve_imports throws).
    std::string err_file;
    uint32_t err_line = 0;

    struct Pos { uint32_t file; uint32_t line; };

    const std::string& file_name(uint32_t f) const {
        static const std::string empty;
        return f < files.size() ? files[f] : empty;
    }

    // Original (file, line) for a 1-based line of the inlined text. Lines past
    // the end (EOF errors) extrapolate from the last segment of the root file;
    // an unmapped line, or an empty map, is the identity on file 0.
    Pos map(uint32_t out_line) const {
        if (out_line == 0 || segs.empty()) return {0, out_line};
        size_t lo = 0, hi = segs.size();  // first seg with out_first > out_line
        while (lo < hi) {
            size_t mid = (lo + hi) / 2;
            if (segs[mid].out_first <= out_line) lo = mid + 1; else hi = mid;
        }
        if (lo > 0) {
            const Seg& s = segs[lo - 1];
            if (out_line < s.out_first + s.count)
                return {s.file, s.src_first + (out_line - s.out_first)};
        }
        const Seg& last = segs.back();
        if (out_line >= last.out_first + last.count) {
            for (size_t i = segs.size(); i-- > 0;) {
                const Seg& s = segs[i];
                if (s.file != 0) continue;
                uint32_t end_out = s.out_first + s.count - 1;
                uint32_t end_src = s.src_first + s.count - 1;
                return {0, end_src + (out_line - end_out)};
            }
        }
        return {0, out_line};
    }

    // "path:L:C", "path:L" when col == 0, "path" when line == 0.
    // `line` is a line of the inlined text.
    std::string format(uint32_t line, uint32_t col) const {
        Pos p = map(line);
        std::string path = file_name(p.file);
        if (line == 0) return path;
        std::string s = path + ":" + std::to_string(p.line);
        if (col != 0) s += ":" + std::to_string(col);
        return s;
    }
};

inline std::string format_diag(const SourceMap& m, uint32_t line, uint32_t col,
                               const std::string& msg) {
    return m.format(line, col) + ": " + msg;
}

} // namespace ember
