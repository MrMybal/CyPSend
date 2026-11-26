# A stand-alone consumer of the installed package. It is not part of the main build: configure it
# against an install prefix to check that find_package(CyPSend) works.
#
#   cmake --install build/release --config Release --prefix <prefix>
#   cmake -S tests/package -B build/package -DCMAKE_PREFIX_PATH=<prefix>
#   cmake --build build/package --config Release
cmake_minimum_required(VERSION 3.24)
project(CyPSendPackageTest LANGUAGES CXX)

find_package(CyPSend 0.1 CONFIG REQUIRED COMPONENTS Blake3)

add_executable(CyPSendPackageTest main.cpp)
target_link_libraries(CyPSendPackageTest PRIVATE CyPSend::CyPSend)
