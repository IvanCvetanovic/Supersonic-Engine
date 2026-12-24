# Run before GameScripts is linked under MSVC (plugins/CMakeLists.txt, S30): moves the last link's GameScripts.pdb to GameScripts.previous.pdb, so a link does
# not have to write over a file a debugger holds open. A move that fails changes nothing and fails nothing.
if (DEFINED PDB AND EXISTS "${PDB}")
    get_filename_component(_folder "${PDB}" DIRECTORY)
    execute_process(COMMAND "${CMAKE_COMMAND}" -E rename "${PDB}" "${_folder}/GameScripts.previous.pdb")
endif()
