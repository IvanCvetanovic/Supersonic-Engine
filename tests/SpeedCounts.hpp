#pragma once

// THE COUNTS FILE, and the comparator that holds a run against it (tools/speed/counts.json, section "cpu").
//
// A count is a property: the same scene, stepped the same number of times, does the same amount of work on every machine, and the
// file says how much. A comparator that cannot fail is the failure this repository has shipped before, so the suite also feeds
// it a perturbed copy of the very file it reads and requires it to fail, naming the entry (test_speed).
//
// The file is edited by nobody to make a failing run pass: a count that moves because the engine now does different work is
// re-recorded with `speed_bench --print-cpu-counts`, and the commit or UPGRADING entry that does it says why, the way a replay
// golden's move is said.

#include "SpeedScenes.hpp"
#include "core/Json.hpp"

#include <cmath>
#include <cstdint>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace Supersonic::SpeedCounts {

struct SceneRun {
    std::string name;
    int ticks{0};
    SpeedScenes::RunCounts counts;
};

struct Comparison {
    std::vector<std::string> failures;
    std::vector<std::string> warnings;
    bool Ok() const { return failures.empty(); }
};

inline std::string FieldsJson(const SimCounts& counts, bool flowsOnly, const char* indent) {
    std::ostringstream out;
    bool first = true;
    for (const SimCountsField& field : kSimCountsFields) {
        if (flowsOnly && field.gauge) continue;
        out << (first ? "" : ",\n") << indent << "\"" << field.key << "\": " << counts.*field.member;
        first = false;
    }
    return out.str();
}

// The "cpu" section as the file holds it (the key and its braces included), for pasting after a deliberate move.
inline std::string CpuSectionJson(const std::vector<SceneRun>& runs) {
    std::ostringstream out;
    out << "  \"cpu\": {\n";
    for (size_t i = 0; i < runs.size(); ++i) {
        const SceneRun& run = runs[i];
        out << "    \"" << run.name << "\": {\n";
        out << "      \"ticks\": " << run.ticks << ",\n";
        out << "      \"last\": {\n" << FieldsJson(run.counts.last, false, "        ") << "\n      },\n";
        out << "      \"sum\": {\n" << FieldsJson(run.counts.flowSums, true, "        ") << "\n      }\n";
        out << "    }" << (i + 1 < runs.size() ? "," : "") << "\n";
    }
    out << "  }";
    return out.str();
}

// A number the file holds, as the file wrote it: an integer in full (a count of a million prints as 1039916, not 1.03668e+06, so
// that a failure gives both numbers exactly), anything else as the double it is.
inline std::string NumberText(double value) {
    std::ostringstream text;
    if (value >= 0.0 && value < 1.0e18 && value == std::floor(value)) {
        text << static_cast<uint64_t>(value);
    } else {
        text.precision(17);
        text << value;
    }
    return text.str();
}

inline void compareFields(const Json::Value& expected, const SimCounts& actual, bool flowsOnly,
                          const std::string& where, Comparison& result) {
    if (!expected.IsObject()) {
        result.failures.push_back(where + ": the file has no such object");
        return;
    }
    for (const SimCountsField& field : kSimCountsFields) {
        if (flowsOnly && field.gauge) continue;
        if (!expected.Has(field.key)) {
            result.failures.push_back(where + "." + field.key + ": the file has no value for it");
            continue;
        }
        const double recorded = expected[field.key].AsNumber(-1.0);
        const uint32_t counted = actual.*field.member;
        if (recorded != static_cast<double>(counted)) {
            std::ostringstream message;
            message << where << "." << field.key << ": counted " << counted << ", the file says " << NumberText(recorded);
            result.failures.push_back(message.str());
        }
    }
    for (const auto& entry : expected.AsObject()) {
        bool known = false;
        for (const SimCountsField& field : kSimCountsFields) known = known || entry.first == field.key;
        if (!known) result.warnings.push_back(where + "." + entry.first + ": the file names a field SimCounts no longer has");
    }
}

// `file` is the parsed counts file; `runs` what was counted now; `skipped` the scenes this build declined to run (a Debug
// build with checked iterators), which are neither compared nor warned about.
//   - a scene that ran and has no entry fails: its counts are unrecorded, and a suite that passes having compared nothing is
//     the failure to avoid;
//   - a field that differs fails, naming scene, section, field and both numbers;
//   - a scene the file lists that did not run warns (somebody removed it from the suite, or it is a different build's).
inline Comparison Compare(const Json::Value& file, const std::vector<SceneRun>& runs,
                          const std::vector<std::string>& skipped = {}) {
    Comparison result;
    const Json::Value& cpu = file["cpu"];
    if (!cpu.IsObject()) {
        result.failures.push_back("the counts file has no \"cpu\" section");
        return result;
    }

    for (const SceneRun& run : runs) {
        const std::string where = "cpu." + run.name;
        if (!cpu.Has(run.name)) {
            result.failures.push_back(where + ": the file has no entry for a scene that ran (record it with speed_bench "
                                              "--print-cpu-counts, and say why in the commit)");
            continue;
        }
        const Json::Value& entry = cpu[run.name];
        if (static_cast<int>(entry["ticks"].AsNumber(-1.0)) != run.ticks) {
            std::ostringstream message;
            message << where << ".ticks: stepped " << run.ticks << " frame(s), the file says "
                    << NumberText(entry["ticks"].AsNumber(-1.0)) << " (the counts are exact for one number of frames only)";
            result.failures.push_back(message.str());
            continue;
        }
        compareFields(entry["last"], run.counts.last, false, where + ".last", result);
        compareFields(entry["sum"], run.counts.flowSums, true, where + ".sum", result);
    }

    for (const auto& entry : cpu.AsObject()) {
        bool ran = false;
        for (const SceneRun& run : runs) ran = ran || run.name == entry.first;
        for (const std::string& name : skipped) ran = ran || name == entry.first;
        if (!ran) result.warnings.push_back("cpu." + entry.first + ": recorded in the file and not run here");
    }
    return result;
}

} // namespace Supersonic::SpeedCounts
