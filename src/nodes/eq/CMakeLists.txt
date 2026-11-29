# ear_node_eq: the "eq" node type, a parametric equaliser of 1 to 8 bands in series, the same on every channel, every
# adjustment live but the channel count, which reshapes the node in place (docs/node-types.md#eq).
ear_node_type(SOURCES eq.cpp TESTS tests/eq_test.cpp)
# ear_dsp: its state-variable filter and the state the instance keeps across a change and a start, in eq_spec.hpp.
target_link_libraries(ear_node_eq PUBLIC ear_dsp)
