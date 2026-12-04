# CMake generated Testfile for 
# Source directory: /home/user/djay_wave_den/app
# Build directory: /home/user/djay_wave_den/app-build
# 
# This file includes the relevant testing commands required for 
# testing this directory and lists subdirectories to be tested as well.
add_test([=[core_tests]=] "/home/user/djay_wave_den/app-build/core_tests")
set_tests_properties([=[core_tests]=] PROPERTIES  TIMEOUT "300" _BACKTRACE_TRIPLES "/home/user/djay_wave_den/app/CMakeLists.txt;127;add_test;/home/user/djay_wave_den/app/CMakeLists.txt;0;")
add_test([=[app_tests]=] "/home/user/djay_wave_den/app-build/app_tests")
set_tests_properties([=[app_tests]=] PROPERTIES  ENVIRONMENT "QT_QPA_PLATFORM=offscreen" TIMEOUT "300" _BACKTRACE_TRIPLES "/home/user/djay_wave_den/app/CMakeLists.txt;132;add_test;/home/user/djay_wave_den/app/CMakeLists.txt;0;")
