include(GoogleTest) # Todo install GoogleTests?

# Set common include directories
set(COMMON_INCLUDE_DIRS
    ${CMAKE_CURRENT_BINARY_DIR}/../src/training
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ccutil
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/ccstruct
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/viewer
    ${CMAKE_CURRENT_SOURCE_DIR}/../include
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/training/unicharset
    ${CMAKE_CURRENT_SOURCE_DIR}/../src/training/common)

if (MSVC)
    set(TESSBIN_DIR ${EXECUTABLE_OUTPUT_PATH}/$<CONFIG>)
else()
    set(TESSBIN_DIR ${EXECUTABLE_OUTPUT_PATH})
endif()

# Set common compile definitions
set(COMMON_COMPILE_DEFINITIONS
    "-DTESTING_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../test/testing\""
    # Trained data models are downloaded to a sibling 'tessdata' directory (see
    # the CI workflows), matching the autotools TESSDATA_DIR; the in-tree
    # tessdata/ holds only config files.
    "-DTESSDATA_DIR=\"${CMAKE_SOURCE_DIR}/../tessdata\""
    "-DTESSBIN_DIR=\"${TESSBIN_DIR}\""
    "-DTESTDATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../test/testdata\""
    "-DLANGDATA_DIR=\"${CMAKE_CURRENT_SOURCE_DIR}/../langdata_lstm\"")

file(
  GLOB TEST_SOURCES
  RELATIVE ${CMAKE_CURRENT_SOURCE_DIR}
  "*.cc")

set(COMMON_LINK_LIBS libtesseract GTest::gtest_main common_training
                     unicharset_training)

set(GMOCK_TESTS
    baseapi_test
    lang_model_test
    pango_font_info_test
    progress_test
    unichar_test
    unicharset_test
    validator_test)

set(TRAINING_TESTS
    commandlineflags_test.cc
    dawg_test.cc
    dropout_test.cc
    lstm_recode_test.cc
    lstm_squashed_test.cc
    lstm_test.cc
    networkbuilder_test.cc
    normstrngs_test.cc
    unichar_test.cc
    unicharcompress_test.cc
    unicharset_test.cc
    validate_grapheme_test.cc
    validate_indic_test.cc
    validate_javanese_test.cc
    validate_khmer_test.cc
    validate_myanmar_test.cc
    validator_test.cc)

set(PANGO_TESTS ligature_table_test.cc pango_font_info_test.cc stringrenderer_test.cc)

set(LEGACY_TESTS
    adaptive_templates_test.cc
    adaptive_test.cc
    applybox_test.cc
    bitvector_test.cc
    equationdetect_test.cc
    indexmapbidi_test.cc
    intfeaturemap_test.cc
    intproto_addclass_test.cc
    intproto_test.cc
    mastertrainer_test.cc
    normproto_test.cc
    osd_test.cc
    params_model_test.cc
    shapetable_test.cc
    textlineprojection_test.cc)

if(BUILD_TRAINING_TOOLS AND PANGO_FOUND)
  list(APPEND COMMON_INCLUDE_DIRS
       ${CMAKE_CURRENT_SOURCE_DIR}/../src/training/pango ${PANGO_INCLUDE_DIRS})

else()
  list(REMOVE_ITEM TEST_SOURCES ${PANGO_TESTS})
endif()

if(DISABLED_LEGACY_ENGINE)
  list(REMOVE_ITEM TEST_SOURCES ${LEGACY_TESTS})
endif()

if(NOT BUILD_TRAINING_TOOLS)
  list(REMOVE_ITEM TEST_SOURCES ${TRAINING_TESTS})
endif()

set(UTF8_TEST_EXTRA_SRC util/utf8/unilib.cc util/utf8/unicodetext.cc
                        third_party/utf/rune.c)
set(UTF8_TEST_NAMES normstrngs_test pango_font_info_test tatweel_test)

message(STATUS "Enabled tests: ${TEST_SOURCES}")

foreach(test_source IN LISTS TEST_SOURCES)
  get_filename_component(test_name ${test_source} NAME_WE)
  set(test_sources ${test_source})
  set(test_include_dirs ${COMMON_INCLUDE_DIRS})
  if(${test_source} IN_LIST PANGO_TESTS)
    list(APPEND COMMON_LINK_LIBS pango_training ${PANGO_LIBRARIES})
  endif()
  if(${test_name} IN_LIST UTF8_TEST_NAMES)
    list(APPEND test_sources ${UTF8_TEST_EXTRA_SRC})
    list(APPEND test_include_dirs ${CMAKE_CURRENT_SOURCE_DIR}
         ${CMAKE_CURRENT_SOURCE_DIR}/util/utf8)
  endif()
  add_executable(${test_name} ${test_sources})
  if(test_name IN_LIST GMOCK_TESTS)
    target_link_libraries(${test_name} PRIVATE GTest::gmock)
  endif()
  target_compile_definitions(${test_name} PRIVATE ${COMMON_COMPILE_DEFINITIONS})
  # BEFORE: the in-tree include/ must take precedence over any system-installed
  # Tesseract headers (e.g. a Homebrew tesseract in the same prefix as TIFF),
  # matching how libtesseract itself is compiled.
  target_include_directories(${test_name} BEFORE PRIVATE ${test_include_dirs})
  target_link_libraries(${test_name} PRIVATE ${COMMON_LINK_LIBS})
  add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

# C API smoke test: this target is compiled as C to prove that a C translation
# unit can include capi.h and link against libtesseract. The `*.cc` glob above
# deliberately skips it, so it is declared explicitly.
add_executable(capiexample_c_test capiexample_c_test.c)
target_compile_definitions(capiexample_c_test PRIVATE ${COMMON_COMPILE_DEFINITIONS})
target_include_directories(capiexample_c_test BEFORE PRIVATE ${COMMON_INCLUDE_DIRS})
target_link_libraries(capiexample_c_test PRIVATE libtesseract)
# libtesseract is C++, so the C sources still have to be linked by the C++
# driver to pull in the C++ runtime.
set_target_properties(capiexample_c_test PROPERTIES LINKER_LANGUAGE CXX)
add_test(NAME capiexample_c_test COMMAND capiexample_c_test)

# Discover tests gtest_discover_tests(apiexample_test baseapi_test
# baseapi_thread_test) add_test(baseapi_gtests baseapi_test.cc)
