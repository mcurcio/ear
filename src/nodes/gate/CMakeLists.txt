# ear_node_gate: the "gate" node type, a noise gate on every channel that opens from its `key` input, every adjustment
# live but its channel count and `key`, which reshape it in place (docs/node-types.md#gate).
ear_node_type(SOURCES gate.cpp TESTS tests/gate_test.cpp)
# ear_dsp: its peak holds and the gain's followers, kept by the instance across a change and a start, in gate_spec.hpp.
target_link_libraries(ear_node_gate PUBLIC ear_dsp)
