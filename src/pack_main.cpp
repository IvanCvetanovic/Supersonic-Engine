// SupersonicPack (HU12): packs a game's files, lists a pack, verifies it, and writes the index an APK's listing needs. All of it is core/PackTool.hpp.

#include <exception>
#include <iostream>
#include <string>
#include <vector>

#include "core/PackTool.hpp"

int main(int argc, char** argv) {
    try {
        return Supersonic::RunPackTool(std::vector<std::string>(argv + (argc > 0 ? 1 : 0), argv + argc), std::cout, std::cerr);
    } catch (const std::exception& error) {
        std::cerr << "SupersonicPack: " << error.what() << "\n";
        return 1;
    }
}
