cmake_minimum_required(VERSION 3.16)
project(shared_ledger LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

find_package(SQLite3 REQUIRED)
find_package(OpenSSL REQUIRED)
find_package(Threads REQUIRED)

# 编译账本库、命令行程序和测试。
add_library(ledger
  src/ledger/app.cpp
  src/ledger/runner.cpp
  src/ledger/clock.cpp
  src/ledger/common.cpp
  src/ledger/auth.cpp
  src/ledger/members.cpp
  src/ledger/entries.cpp
  src/ledger/query.cpp
  src/ledger/budget.cpp
  src/ledger/settlement.cpp
  src/ledger/logs.cpp
  src/ledger/demo.cpp
)
target_include_directories(ledger PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(ledger PUBLIC SQLite3::SQLite3 OpenSSL::Crypto)
target_compile_options(ledger PRIVATE -Wall -Wextra -Wpedantic)

add_executable(ledger-cli src/main.cpp src/cli/cli.cpp src/gui/gui.cpp)
target_link_libraries(ledger-cli PRIVATE ledger Threads::Threads)
target_compile_definitions(ledger-cli PRIVATE
  LEDGER_SOURCE_WEB="${CMAKE_CURRENT_SOURCE_DIR}/../frontend")
target_compile_options(ledger-cli PRIVATE -Wall -Wextra -Wpedantic)
set_target_properties(ledger-cli PROPERTIES OUTPUT_NAME ledger)

add_executable(ledger-tests tests/test_main.cpp)
target_link_libraries(ledger-tests PRIVATE ledger)
target_compile_options(ledger-tests PRIVATE -Wall -Wextra -Wpedantic)

add_executable(ledger-lab4-tests tests/test_lab4.cpp)
target_link_libraries(ledger-lab4-tests PRIVATE ledger Threads::Threads)
target_compile_options(ledger-lab4-tests PRIVATE -Wall -Wextra -Wpedantic)

enable_testing()
add_test(NAME rules COMMAND ledger-tests)
add_test(NAME lab4_unit_and_integration COMMAND ledger-lab4-tests)
