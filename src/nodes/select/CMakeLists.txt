# ear_node_select: the "select" node type, a source selector of up to 8 inputs that crossfades at equal power from what
# plays to the input chosen, every adjustment live but the counts, which reshape the node in place
# (docs/node-types.md#select).
ear_node_type(SOURCES select.cpp TESTS tests/select_test.cpp)
# ear_dsp: its equal-power fade and the state the instance keeps across a change and a start, in select_spec.hpp.
target_link_libraries(ear_node_select PUBLIC ear_dsp)
