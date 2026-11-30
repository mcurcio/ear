# ear_control: the control surface, pure (docs/architecture.md#packages): standard output's one encoder (every
# record, docs/output-records.md; its schema test/protocol/output-records.json); the
# plain types of ear.conf's state on the wire (places, diagnostics, the file's state and its
# refusals) and the interfaces at its edge to the graph file
# keeper (requests.hpp, docs/graph-file.md); the one decoder and encoder of node and
# route JSON; the JSON-RPC protocol (envelope, commands, events, sessions, subscriptions, the sound-card list's wire and
# the lister it is read through); the feed that carries the logs and the ear-wide diagnostics to the control
# thread beside the gateway; and MainLoopGateway,
# the one crossing between the main loop and the control thread for the graph's ordered stream. No sockets and no threads of
# its own: ear_server carries its messages.
add_library(ear_control STATIC
	commands.cpp
	companions_wire.cpp
	control_feed.cpp
	events.cpp
	gateway.cpp
	gestures_wire.cpp
	graph_file_state.cpp
	graph_json.cpp
	rpc.cpp
	session.cpp
	sound_cards.cpp
	status_log.cpp
	type_schemas.cpp)
# Header set and its standalone compile check: see src/core/CMakeLists.txt.
target_sources(ear_control PUBLIC FILE_SET HEADERS BASE_DIRS include FILES
	include/ear/control/commands.hpp
	include/ear/control/companions_wire.hpp
	include/ear/control/control_feed.hpp
	include/ear/control/events.hpp
	include/ear/control/gateway.hpp
	include/ear/control/graph_file_state.hpp
	include/ear/control/graph_json.hpp
	include/ear/control/lifecycle_wire.hpp
	include/ear/control/requests.hpp
	include/ear/control/rpc.hpp
	include/ear/control/session.hpp
	include/ear/control/sound_cards.hpp
	include/ear/control/status_log.hpp
	include/ear/control/type_schemas.hpp)
set_target_properties(ear_control PROPERTIES VERIFY_INTERFACE_HEADER_SETS ON)
target_link_libraries(ear_control PUBLIC ear_core)

if(BUILD_TESTS)
	add_executable(ear_control_tests
		tests/commands_test.cpp
		tests/control_feed_test.cpp
		tests/events_test.cpp
		tests/gateway_test.cpp
		tests/graph_file_state_test.cpp
		tests/graph_json_test.cpp
		tests/rpc_test.cpp
		tests/session_test.cpp
		tests/status_log_test.cpp
		tests/type_schemas_test.cpp)
	target_link_libraries(ear_control_tests PRIVATE ear_control ear_catch_main)
	# The wire format's fixtures, shared with the web UI's tests (docs/control-port.md).
	target_compile_definitions(ear_control_tests PRIVATE
		EAR_PROTOCOL_DIR="${PROJECT_SOURCE_DIR}/test/protocol")
	add_dependencies(ear_control_tests ear_control_verify_interface_header_sets)
	ear_catch_tests(ear_control_tests)
endif()
