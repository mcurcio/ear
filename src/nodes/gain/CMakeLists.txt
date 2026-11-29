# ear_node_gain: the "gain" node type, a gain per channel with every adjustment live but the channel count
# (docs/node-types.md#gain).
ear_node_type(SOURCES gain.cpp TESTS tests/gain_test.cpp)
# ear_dsp: its dB to factor conversion, in gain_spec.hpp, which its tests include too.
target_link_libraries(ear_node_gain PUBLIC ear_dsp)
