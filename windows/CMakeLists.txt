cmake_minimum_required(VERSION 3.20)
cmake_policy(SET CMP0091 NEW)

project(suzu_windows_client LANGUAGES CXX)

# Statically link the MSVC CRT (/MT) so SuzuTIP.dll (x86/x64), SuzuServer.exe,
# and SuzuControl.dll do not depend on preinstalled VC++ Redistributable DLLs.
if(MSVC)
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
endif()

if(NOT WIN32)
  message(FATAL_ERROR "windows/CMakeLists.txt targets Windows. To run platform-independent protocol tests on macOS/Linux, configure windows/SuzuProtocol directly.")
endif()

enable_testing()

add_subdirectory(SuzuProtocol)
add_subdirectory(SuzuTransport)
add_subdirectory(SuzuSkin)
add_subdirectory(SuzuTIP)
add_subdirectory(tests/integration)

# x86 builds ONLY protocol, pipe transport, TIP (x86), and IPC test client.
# Server and Control bridge are x64-only.
if(CMAKE_SIZEOF_VOID_P EQUAL 8)
  add_subdirectory(SuzuServer)
  add_subdirectory(SuzuSetup)
  add_subdirectory(SuzuControl)
  add_subdirectory(tests/key_contract)
endif()
