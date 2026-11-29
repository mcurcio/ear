# ear_node_delay: the "delay" node type, every channel delayed by its own whole frames, each delay a change in place
# that crossfades from the old tap and declares the new latency, its channel count a reshape in place
# (docs/node-types.md#delay).
ear_node_type(SOURCES delay.cpp TESTS tests/delay_test.cpp)
# ear_dsp: its delay lines and tap crossfades, kept by the instance across a change and a start, in delay_spec.hpp.
target_link_libraries(ear_node_delay PUBLIC ear_dsp)
