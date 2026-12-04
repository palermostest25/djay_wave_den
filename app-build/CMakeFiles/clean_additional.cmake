# Additional clean files
cmake_minimum_required(VERSION 3.16)

if("${CONFIG}" STREQUAL "" OR "${CONFIG}" STREQUAL "")
  file(REMOVE_RECURSE
  "CMakeFiles/DjayWave_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/DjayWave_autogen.dir/ParseCache.txt"
  "CMakeFiles/app_tests_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/app_tests_autogen.dir/ParseCache.txt"
  "CMakeFiles/core_tests_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/core_tests_autogen.dir/ParseCache.txt"
  "CMakeFiles/sqlcipher_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/sqlcipher_autogen.dir/ParseCache.txt"
  "CMakeFiles/waveapp_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/waveapp_autogen.dir/ParseCache.txt"
  "CMakeFiles/wavecore_autogen.dir/AutogenUsed.txt"
  "CMakeFiles/wavecore_autogen.dir/ParseCache.txt"
  "DjayWave_autogen"
  "app_tests_autogen"
  "core_tests_autogen"
  "sqlcipher_autogen"
  "waveapp_autogen"
  "wavecore_autogen"
  )
endif()
