# Included only by the x64 application, never by the TSF-only build.
set(private_build "${CMAKE_CURRENT_SOURCE_DIR}/build/traditional")
set(private_deps "${CMAKE_CURRENT_SOURCE_DIR}/.deps/traditional")
add_custom_target(stage_traditional
    COMMAND ${CMAKE_COMMAND} -E make_directory "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/data"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${private_build}/EuphonyTraditional.dll" "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/"
    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${private_build}/data/sc.dict" "${private_build}/data/mixed.tsv"
            "${CMAKE_RUNTIME_OUTPUT_DIRECTORY}/data/" VERBATIM)
add_dependencies(EuphonyBroker stage_traditional)
install(FILES "${private_build}/EuphonyTraditional.dll" DESTINATION .)
install(FILES "${private_build}/data/sc.dict" "${private_build}/data/mixed.tsv" DESTINATION data)
set(notices licenses/traditional)
foreach(name libime fcitx kenlm zstd)
    install(FILES "${private_deps}/cache/${name}.tar.gz" DESTINATION "${notices}/sources")
endforeach()
foreach(name libime fcitx)
    install(DIRECTORY "${private_deps}/${name}/LICENSES/" DESTINATION "${notices}/${name}")
endforeach()
install(FILES "${private_deps}/zstd/LICENSE" DESTINATION "${notices}/zstd")
install(FILES "${private_deps}/llvm-mingw/LICENSE.TXT" DESTINATION "${notices}/llvm-mingw")
install(FILES "${private_deps}/kenlm/LICENSE" "${private_deps}/kenlm/COPYING"
    "${private_deps}/kenlm/COPYING.3" "${private_deps}/kenlm/COPYING.LESSER.3" DESTINATION "${notices}/kenlm")
install(FILES "${private_deps}/kenlm/util/double-conversion/LICENSE" DESTINATION "${notices}/double-conversion")
install(FILES traditional/CMakeLists.txt traditional/traditional.cpp traditional/traditional.h
    traditional/compile_dictionary.cpp traditional/sources.json traditional/README.md DESTINATION "${notices}/traditional")
install(FILES tools/traditional.py DESTINATION "${notices}/tools")
install(FILES tests/traditional_tests.cpp DESTINATION "${notices}/tests")
install(FILES vcpkg.json DESTINATION "${notices}")

if(BUILD_TESTING)
    add_executable(traditional_tests tests/traditional_tests.cpp)
    target_include_directories(traditional_tests PRIVATE traditional)
    target_compile_definitions(traditional_tests PRIVATE ET_REQUIRE_MSVC=1)
    add_test(NAME traditional COMMAND traditional_tests)
    set_tests_properties(traditional PROPERTIES WORKING_DIRECTORY "${private_build}" TIMEOUT 60)
endif()
