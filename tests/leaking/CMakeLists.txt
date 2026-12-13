add_executable(leaking_stress_test main.cpp)
target_link_libraries(leaking_stress_test PRIVATE solis)
set_target_properties(leaking_stress_test PROPERTIES
    RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/tests"
)

# sudo apt install -y g++-10

# rm -rf CMakeCache.txt CMakeFiles
# cmake .. -DCMAKE_C_COMPILER=gcc-10 -DCMAKE_CXX_COMPILER=g++-10 -DSTRESS_TEST=ON -DSOLIS_ENABLE_TSAN=ON -DSOLIS_ENABLE_ASAN=OFF
# make -j7
# ./tests/leaking_stress_test 5 10000

# rm -rf CMakeCache.txt CMakeFiles
# cmake .. -DCMAKE_C_COMPILER=gcc-10 -DCMAKE_CXX_COMPILER=g++-10 -DSTRESS_TEST=ON -DSOLIS_ENABLE_TSAN=OFF -DSOLIS_ENABLE_ASAN=ON
# make -j7
# ./tests/leaking_stress_test 5 10000
