cmake_minimum_required(VERSION 3.13)
project(MinisearchTurbo)

add_library(
    react-native-minisearch-turbo    STATIC
    ../cpp/MinisearchTurboImpl.cpp
)

set_target_properties(
    react-native-minisearch-turbo PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
)

target_include_directories(
    react-native-minisearch-turbo    PUBLIC
    ../cpp
)

target_link_libraries(
    react-native-minisearch-turbo    jsi
    reactnative
    react_codegen_MinisearchTurboSpec
)
