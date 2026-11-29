# ear_node_mix: the "mix" node type, a console of up to 8 inputs, each with its own level and mute, and a master level,
# every adjustment live but the counts, which reshape the node in place (docs/node-types.md#mix).
ear_node_type(SOURCES mix.cpp TESTS tests/mix_test.cpp)
# ear_dsp: its dB to factor conversion, in mix_spec.hpp, which its tests include too.
target_link_libraries(ear_node_mix PUBLIC ear_dsp)
