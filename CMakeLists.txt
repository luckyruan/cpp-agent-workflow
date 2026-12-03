cmake_minimum_required(VERSION 3.16)
project(cpp_agent_workflow LANGUAGES CXX)

find_package(Threads REQUIRED)

add_library(workflow src/workflow.cpp)
target_include_directories(workflow PUBLIC include)
target_include_directories(workflow SYSTEM PUBLIC third_party)
target_compile_features(workflow PUBLIC cxx_std_20)
target_link_libraries(workflow PUBLIC Threads::Threads)

add_executable(cpp-agent-workflow src/main.cpp)
target_link_libraries(cpp-agent-workflow PRIVATE workflow)

include(CTest)
if(BUILD_TESTING)
    add_executable(workflow-tests tests/workflow_tests.cpp)
    target_link_libraries(workflow-tests PRIVATE workflow)
    add_test(NAME workflow-tests COMMAND workflow-tests)
    set_tests_properties(workflow-tests PROPERTIES TIMEOUT 15)
endif()
