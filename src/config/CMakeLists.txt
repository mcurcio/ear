# ear_config: the graph file in knobly, mcurcio/knobly (docs/graph-file.md): ear.conf loaded
# with knobly and read with ear's directives into a wanted graph, with knobly's diagnostics and ear's
# own, placed in the wire's units; and the graph file keeper, which keeps it on one background thread
# (the working copy, its judging on the main loop, the folder watch and the writes). knobly is private
# to it: its internal headers are in src/config/ (never included by another package), and the one
# public header (include/ear/config/graph_file_keeper.hpp) holds no knobly type.
# knobly is in compiled mode (CMakeLists.txt, KNOBLY_COMPILED), so its definitions are compiled
# once, in knobly_implementation.cpp.
add_library(ear_config STATIC
	graph_file_disk.cpp
	graph_file_keeper.cpp
	graph_file_model.cpp
	keeper.cpp
	keeper_thread.cpp
	knobly_implementation.cpp
	main_loop_side.cpp
	place.cpp
	reach_index.cpp)
# Header set and its standalone compile check: see src/core/CMakeLists.txt.
target_sources(ear_config PUBLIC FILE_SET HEADERS BASE_DIRS include FILES
	include/ear/config/graph_file_keeper.hpp)
set_target_properties(ear_config PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
target_link_libraries(ear_config PUBLIC ear_core ear_control ear_folder PRIVATE knobly::knobly)

if(BUILD_TESTS)
	add_executable(ear_config_tests
		tests/graph_file_disabled_test.cpp
		tests/graph_file_edit_test.cpp
		tests/graph_file_keeper_test.cpp
		tests/graph_file_model_test.cpp
		tests/graph_file_naming_test.cpp
		tests/graph_file_node_text_test.cpp
		tests/keeper_test.cpp
		tests/keeper_thread_test.cpp
		tests/main_loop_side_test.cpp
		tests/place_test.cpp
		tests/reach_index_test.cpp
		tests/test_types.cpp)
	target_include_directories(ear_config_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(ear_config_tests PRIVATE ear_config knobly::knobly ear_catch_main ear_temp_folder)
	add_dependencies(ear_config_tests ear_config_verify_interface_header_sets)
	ear_catch_tests(ear_config_tests)
endif()
