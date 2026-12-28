cmake_minimum_required(VERSION 3.7)
project(Filters)

include(filters.cmake)

add_definitions(-fpic)

SET(PRORESRAW_SRC
        ${CMAKE_CURRENT_SOURCE_DIR}/dec_prores_raw.c
        ${CMAKE_CURRENT_SOURCE_DIR}/prores_raw.c
        ${CMAKE_CURRENT_SOURCE_DIR}/develop.c
)

SET(PRORESRAW_INC
        ${CMAKE_CURRENT_SOURCE_DIR}
        ${CMAKE_CURRENT_SOURCE_DIR}/include
)

set_source_files_properties(${PRORESRAW_SRC} PROPERTIES COMPILE_FLAGS "-O3 -msimd128")

add_filter(proresraw
        "${PRORESRAW_SRC}"
        ""
        []
        ""
        "${PRORESRAW_INC}"
        ""
        "1")
