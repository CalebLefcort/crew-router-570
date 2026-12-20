cmake_minimum_required(VERSION 3.18)
project(crew_router CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
# No fused multiply-add contraction, so the CPU and GPU scorers do identical
# floating-point arithmetic.
set(CMAKE_CXX_FLAGS_RELEASE "-O3 -march=native -ffp-contract=off")

find_package(OpenMP REQUIRED)
find_package(Threads REQUIRED)

add_library(crcore
  src/graph.cpp
  src/instance.cpp
  src/drive_matrix.cpp
  src/traffic.cpp
  src/problem.cpp
  src/moves.cpp
  src/search.cpp
  src/decompose.cpp
  src/reschedule.cpp
  src/plan_io.cpp)
target_include_directories(crcore PUBLIC src)
target_link_libraries(crcore PUBLIC OpenMP::OpenMP_CXX Threads::Threads)
target_compile_options(crcore PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra>)

# GPU move scoring (optional): built when a CUDA compiler is found.
# The kernel (gpu_kernels.cu) uses no C++ standard library, because nvcc 11.5
# cannot parse GCC 11's <functional>; the host code is ordinary C++.
include(CheckLanguage)
check_language(CUDA)
if(CMAKE_CUDA_COMPILER)
  set(CMAKE_CUDA_ARCHITECTURES 86)  # RTX 30-series
  enable_language(CUDA)
  find_package(CUDAToolkit REQUIRED)
  set(CMAKE_CUDA_STANDARD 17)
  target_sources(crcore PRIVATE src/gpu_kernels.cu src/gpu_scoring.cpp)
  set_target_properties(crcore PROPERTIES CUDA_ARCHITECTURES 86)
  target_compile_options(crcore PRIVATE $<$<COMPILE_LANGUAGE:CUDA>:-O3 -fmad=false>)
  target_link_libraries(crcore PUBLIC CUDA::cudart)
  message(STATUS "CUDA found: building GPU move scoring")
else()
  target_sources(crcore PRIVATE src/gpu_scoring_stub.cpp)
  message(STATUS "No CUDA compiler: GPU move scoring disabled")
endif()

foreach(tool make_instance build_matrix bench_matrix bench_scoring solve evaluate_plan reschedule)
  add_executable(${tool} tools/${tool}.cpp)
  target_link_libraries(${tool} PRIVATE crcore)
  target_compile_options(${tool} PRIVATE -Wall -Wextra)
endforeach()

enable_testing()
foreach(t core solver gpu reschedule)
  add_executable(test_${t} tests/test_${t}.cpp)
  target_link_libraries(test_${t} PRIVATE crcore)
  add_test(NAME ${t} COMMAND test_${t})
endforeach()
