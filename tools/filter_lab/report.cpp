// filter_lab report writers: SVG plots, Markdown, CSV/TSV, WAV.
#include "lab.hpp"

#include <algorithm>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace flab {

bool write_file(const std::string& path, const std::string& data) {
    std::ofstream o(path, std::ios::binary);
    if (!o) return false;
    o.write(data.data(), std::streamsize(data.size()));
    return bool(o);
}

bool write_wav_f32(const std::string& path, const std::vector<double>& mono, int rate) {
    std::string b;
    auto u32 = [&](std::uint32_t v) { b.append(reinterpret_cast<char*>(&v), 4); };
    auto u16 = [&](std::uint16_t v) { b.append(reinterpret_cast<char*>(&v), 2); };
    const std::uint32_t bytes = std::uint32_t(mono.size() * 4);
    b += "RIFF"; u32(36 + bytes); b += "WAVEfmt "; u32(16); u16(3); u16(1); u32(std::uint32_t(rate));
    u32(std::uint32_t(rate) * 4); u16(4); u16(32); b += "data"; u32(bytes);
    for (double v : mono) { float f = float(v); b.append(reinterpret_cast<char*>(&f), 4); }
    return write_file(path, b);
}

std::string svg_plot(const std::string& title, const std::vector<std::string>& names,
                     const std::vector<std::vector<double>>& xs, const std::vector<std::vector<double>>& ys,
                     const std::vector<bool>& dashed, double fmax, double ymin, double ymax,
                     const std::string& ylabel) {
    const char* pal[] = {"#1f77b4", "#d62728", "#2ca02c", "#9467bd", "#ff7f0e", "#17becf", "#8c564b", "#e377c2"};
    const double W = 900, H = 520, L = 60, R = 20, T = 40, B = 50, fmin = 10;
    const double pw = W - L - R, ph = H - T - B;
    auto X = [&](double f) { return L + pw * std::log(std::max(f, fmin) / fmin) / std::log(fmax / fmin); };
    auto Y = [&](double v) { return T + ph * (1.0 - (std::min(std::max(v, ymin), ymax) - ymin) / (ymax - ymin)); };
    std::ostringstream o;
    o << "<svg xmlns=\"http://www.w3.org/2000/svg\" width=\"900\" height=\"520\" viewBox=\"0 0 900 520\" "
         "font-family=\"sans-serif\" font-size=\"11\">\n<rect width=\"900\" height=\"520\" fill=\"#ffffff\"/>\n";
    o << "<text x=\"" << L << "\" y=\"24\" font-size=\"14\">" << title << "</text>\n";
    for (double dec = 10; dec <= fmax; dec *= 10)
        for (double mul : {1.0, 2.0, 5.0}) {
            const double f = dec * mul;
            if (f < fmin || f > fmax) continue;
            o << "<line x1=\"" << X(f) << "\" y1=\"" << T << "\" x2=\"" << X(f) << "\" y2=\"" << T + ph
              << "\" stroke=\"" << (mul == 1.0 ? "#c8c8c8" : "#e6e6e6") << "\"/>\n";
            o << "<text x=\"" << X(f) << "\" y=\"" << T + ph + 16 << "\" text-anchor=\"middle\">"
              << (f >= 1000 ? fmt("%gk", f / 1000) : fmt("%g", f)) << "</text>\n";
        }
    const double step = (ymax - ymin) > 60 ? 12 : 6;
    for (double v = ymin; v <= ymax + 1e-9; v += step) {
        o << "<line x1=\"" << L << "\" y1=\"" << Y(v) << "\" x2=\"" << L + pw << "\" y2=\"" << Y(v) << "\" stroke=\"#e6e6e6\"/>\n";
        o << "<text x=\"" << L - 6 << "\" y=\"" << Y(v) + 4 << "\" text-anchor=\"end\">" << fmt("%.0f", v) << "</text>\n";
    }
    o << "<text x=\"" << L + pw / 2 << "\" y=\"" << H - 10 << "\" text-anchor=\"middle\">frequency (Hz, log)</text>\n";
    o << "<text x=\"14\" y=\"" << T + ph / 2 << "\" transform=\"rotate(-90 14 " << T + ph / 2 << ")\" text-anchor=\"middle\">" << ylabel << "</text>\n";
    for (std::size_t i = 0; i < ys.size(); ++i) {
        o << "<polyline fill=\"none\" stroke=\"" << pal[(i / (dashed.size() > 1 && dashed[1] ? 2 : 1)) % 8] << "\" stroke-width=\"1.6\"";
        if (dashed[i]) o << " stroke-dasharray=\"6 4\"";
        o << " points=\"";
        for (std::size_t k = 0; k < ys[i].size(); ++k) if (xs[i][k] <= fmax) o << fmt("%.1f,%.1f ", X(xs[i][k]), Y(ys[i][k]));
        o << "\"/>\n";
    }
    for (std::size_t i = 0; i < names.size() && i < 16; ++i) {
        const double ly = T + 14 + 14.0 * double(i);
        o << "<text x=\"" << L + pw - 190 << "\" y=\"" << ly << "\" fill=\"" << pal[(i / (dashed.size() > 1 && dashed[1] ? 2 : 1)) % 8] << "\">"
          << (dashed[i] ? "-- " : "-- ") << names[i] << "</text>\n";
    }
    o << "</svg>\n";
    return o.str();
}

static std::string slug(const std::string& s) {
    std::string o;
    for (char c : s) o += std::isalnum(static_cast<unsigned char>(c)) ? c : '_';
    return o;
}
static std::string base_of(const std::string& p) {
    auto s = p.find_last_of('/');
    return s == std::string::npos ? p : p.substr(s + 1);
}

void write_report(const std::string& dir, const std::string& title, const SpecCtx& c,
                  const std::vector<CheckResult>& rs) {
    std::ostringstream md, tsv;
    md << "# filter_lab report: " << title << "\n\n";
    md << "- script: `" << c.filter.path << "` (" << c.filter.sha << ")\n";
    md << "- tier: " << c.tier << ", FTZ: " << (c.no_ftz ? "off" : "on (as the VST wrapper)") << ", seed " << c.seed << "\n\n";
    md << "| check | file:line | expected | outcome | verdict |\n|---|---|---|---|---|\n";
    int bad = 0;
    for (auto& r : rs) {
        const bool ok = !r.errored && r.pass == (r.expect == "PASS");
        if (!ok) ++bad;
        md << "| " << r.name << "#" << r.index << " | " << base_of(r.file) << ":" << r.line << " | " << r.expect << " | "
           << (r.pass ? "PASS" : "FAIL") << (r.errored ? " (error)" : "") << " | " << (ok ? "ok" : "**WRONG**") << " |\n";
    }
    md << "\n" << (bad ? "RESULT: FAIL" : "RESULT: OK") << " (" << rs.size() << " checks, " << bad << " unexpected)\n\n";
    tsv << "check\tindex\tfile\tline\texpected\tpoint_pass\tlabel\tmeasured\ttarget\n";
    std::filesystem::create_directories(dir + "/plots");
    std::filesystem::create_directories(dir + "/data");
    for (auto& r : rs) {
        md << "## " << r.name << "#" << r.index << " (" << base_of(r.file) << ":" << r.line << ", expected " << r.expect << ")\n\n";
        if (!r.note.empty()) md << r.note << "\n\n";
        md << "| | point | measured | target |\n|---|---|---|---|\n";
        for (auto& p : r.points) {
            md << "| " << (p.pass ? "PASS" : "FAIL") << " | " << p.label << " | " << p.measured << " | " << p.target << " |\n";
            tsv << r.name << "\t" << r.index << "\t" << base_of(r.file) << "\t" << r.line << "\t" << r.expect << "\t"
                << (p.pass ? 1 : 0) << "\t" << p.label << "\t" << p.measured << "\t" << p.target << "\n";
        }
        md << "\n";
        const std::string stem = slug(base_of(r.file)) + "_" + r.name + "_" + std::to_string(r.index);
        if (!r.plot_svg.empty()) {
            write_file(dir + "/plots/" + stem + ".svg", r.plot_svg);
            md << "![" << stem << "](plots/" << stem << ".svg)\n\n";
        }
        if (!r.csv.empty()) {
            write_file(dir + "/data/" + stem + ".csv", r.csv);
            md << "data: `data/" << stem << ".csv`\n\n";
        }
    }
    write_file(dir + "/report.md", md.str());
    write_file(dir + "/results.tsv", tsv.str());
}

} // namespace flab
