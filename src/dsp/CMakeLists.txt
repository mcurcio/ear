# ear_dsp: the realtime-safe signal blocks the processing node types share (docs/architecture.md#packages): dB and
# factor conversion, a delay line and its tap crossfade, an equal-power fade, filters
# (docs/writing-a-node-type.md#filters), the dynamics blocks (docs/writing-a-node-type.md#dynamics), and the
# per-channel state a type keeps in its instance across a change and a start
# (docs/writing-a-node-type.md#state-across-a-change-and-a-start). No type may link another, so what they share
# lives here, below them. It depends on ear_core alone, for SampleRate and FrameClock; it is no package only main.cpp
# links, so cmake/NodeType.cmake lets a type link it.
add_library(ear_dsp STATIC delay_line.cpp dynamics.cpp svf.cpp)
# Header set and its standalone compile check: see src/core/CMakeLists.txt.
target_sources(ear_dsp PUBLIC FILE_SET HEADERS BASE_DIRS include FILES
	include/ear/dsp/channel_states.hpp
	include/ear/dsp/delay_line.hpp
	include/ear/dsp/dynamics.hpp
	include/ear/dsp/equal_power_fade.hpp
	include/ear/dsp/level.hpp
	include/ear/dsp/linkwitz_riley.hpp
	include/ear/dsp/svf.hpp)
set_target_properties(ear_dsp PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
target_link_libraries(ear_dsp PUBLIC ear_core)

if(BUILD_TESTS)
	# The blocks' own tests, and ChannelStates' rules through a small test type in the type harness;
	# ear_allocation_count: the blocks' per-sample calls allocate nothing.
	add_executable(ear_dsp_tests tests/channel_states_test.cpp tests/delay_line_test.cpp tests/dynamics_test.cpp
		tests/equal_power_fade_test.cpp tests/level_test.cpp tests/linkwitz_riley_test.cpp tests/svf_test.cpp)
	target_link_libraries(ear_dsp_tests PRIVATE ear_dsp ear_type_harness ear_allocation_count ear_catch_main)
	add_dependencies(ear_dsp_tests ear_dsp_verify_interface_header_sets)
	ear_catch_tests(ear_dsp_tests)
endif()
