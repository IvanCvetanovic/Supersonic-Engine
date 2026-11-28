// A stand-in for glslc, for test_shaderlock (tests/shaderlock/run_shaderlock_test.cmake).
//
// The shader tool (tools/ShaderTool.cmake) is written and tested on machines with no glslc at all, and its
// verify, build, lock and scratch commands only mean something when a compiler runs. This one is a pure function
// of what glslc is given, which is all those commands need to be held to: the same source, defines and includes
// give the same bytes, and a change to any of them gives different bytes.
//
//   --version                the text a pinned glslc prints, or FAKE_GLSLC_VERSION when that is set (a compiler
//                            that is NOT the pin, for the tests that must refuse one)
//   [-DNAME] [-I dir] src -o out
//                            writes "FAKESPV", then one line per define, then the source with every
//                            #include "x" replaced by the file it names (the including file's folder first,
//                            then each -I folder), CR removed. A line starting #error fails the compile, as it
//                            would for glslc, and so does a missing source or include.
//
// FAKE_GLSLC_LOG, when set, is a file each compile appends the output's file name (no folder) to, so a test can say
// which jobs were compiled and which were not.
//
// It is NOT a SPIR-V compiler and its output is never run: a picture is not what is being tested here.

#include <algorithm>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

namespace {

// An environment variable's value, and whether it is set at all. std::getenv is what MSVC calls unsafe (C4996, an error under
// /WX, which SUPERSONIC_WERROR turns on for this target), so the Windows branch asks the CRT for a copy, as
// tests/DeviceFixture.hpp does for the device switches.
bool EnvValue(const char* name, std::string& out)
{
#ifdef _WIN32
    char* value = nullptr;
    size_t length = 0;
    const bool set = _dupenv_s(&value, &length, name) == 0 && value != nullptr;
    if (set) {
        out = value;
    }
    std::free(value);
    return set;
#else
    const char* value = std::getenv(name);
    if (value == nullptr) {
        return false;
    }
    out = value;
    return true;
#endif
}

std::string DirOf(const std::string& path)
{
    const size_t slash = path.find_last_of("/\\");
    return slash == std::string::npos ? std::string(".") : path.substr(0, slash);
}

bool ReadFile(const std::string& path, std::string& out)
{
    std::ifstream in(path, std::ios::binary);
    if (!in) {
        return false;
    }
    std::ostringstream text;
    text << in.rdbuf();
    out = text.str();
    out.erase(std::remove(out.begin(), out.end(), '\r'), out.end());
    return true;
}

// The quoted name of an `#include "name"` line, or empty when the line is something else.
std::string IncludeName(const std::string& line)
{
    size_t at = line.find_first_not_of(" \t");
    if (at == std::string::npos || line[at] != '#') {
        return {};
    }
    at = line.find_first_not_of(" \t", at + 1);
    if (at == std::string::npos || line.compare(at, 7, "include") != 0) {
        return {};
    }
    const size_t open = line.find('"', at + 7);
    if (open == std::string::npos) {
        return {};
    }
    const size_t close = line.find('"', open + 1);
    return close == std::string::npos ? std::string() : line.substr(open + 1, close - open - 1);
}

bool Expand(const std::string& path, const std::vector<std::string>& includeDirs, int depth, std::string& out)
{
    if (depth > 16) {
        std::cerr << "fake glslc: includes nested too deep at " << path << "\n";
        return false;
    }
    std::string text;
    if (!ReadFile(path, text)) {
        std::cerr << "fake glslc: cannot read " << path << "\n";
        return false;
    }
    std::istringstream lines(text);
    std::string line;
    while (std::getline(lines, line)) {
        const size_t first = line.find_first_not_of(" \t");
        if (first != std::string::npos && line.compare(first, 6, "#error") == 0) {
            std::cerr << path << ": error: " << line << "\n";
            return false;
        }
        const std::string name = IncludeName(line);
        if (name.empty()) {
            out += line;
            out += '\n';
            continue;
        }
        std::string found;
        std::vector<std::string> candidates{DirOf(path) + "/" + name};
        for (const std::string& dir : includeDirs) {
            candidates.push_back(dir + "/" + name);
        }
        for (const std::string& candidate : candidates) {
            std::ifstream probe(candidate, std::ios::binary);
            if (probe) {
                found = candidate;
                break;
            }
        }
        if (found.empty()) {
            std::cerr << path << ": error: cannot find include \"" << name << "\"\n";
            return false;
        }
        if (!Expand(found, includeDirs, depth + 1, out)) {
            return false;
        }
    }
    return true;
}

} // namespace

int main(int argc, char** argv)
{
    std::vector<std::string> args(argv + 1, argv + argc);

    for (const std::string& arg : args) {
        if (arg == "--version") {
            std::string version;
            if (!EnvValue("FAKE_GLSLC_VERSION", version)) {
                version = "shaderc v2026.3 v2026.3\nspirv-tools fake\nglslang fake\nTarget: SPIR-V 1.0";
            }
            std::cout << version << "\n";
            return 0;
        }
    }

    std::vector<std::string> defines;
    std::vector<std::string> includeDirs;
    std::string source;
    std::string output;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::string& arg = args[i];
        if (arg == "-o" && i + 1 < args.size()) {
            output = args[++i];
        } else if (arg.compare(0, 2, "-D") == 0) {
            defines.push_back(arg.substr(2));
        } else if (arg == "-I" && i + 1 < args.size()) {
            includeDirs.push_back(args[++i]);
        } else if (arg.compare(0, 2, "-I") == 0) {
            includeDirs.push_back(arg.substr(2));
        } else if (!arg.empty() && arg[0] == '-') {
            std::cerr << "fake glslc: unknown option " << arg << "\n";
            return 2;
        } else {
            source = arg;
        }
    }
    if (source.empty() || output.empty()) {
        std::cerr << "fake glslc: needs a source and -o <output>\n";
        return 2;
    }

    std::string body;
    if (!Expand(source, includeDirs, 0, body)) {
        return 1;
    }

    std::ofstream out(output, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::cerr << "fake glslc: cannot write " << output << "\n";
        return 1;
    }
    out << "FAKESPV\n";
    for (const std::string& define : defines) {
        out << "define " << define << "\n";
    }
    out << body;
    out.close();

    std::string log;
    if (EnvValue("FAKE_GLSLC_LOG", log)) {
        std::ofstream logFile(log, std::ios::app);
        const size_t slash = output.find_last_of("/\\");
        logFile << (slash == std::string::npos ? output : output.substr(slash + 1)) << "\n";
    }
    return 0;
}
