# ear_node_tone: the "tone" node type, the same sine on every output channel, its frequency and level live, its channel
# count a reshape in place (docs/node-types.md#tone).
ear_node_type(SOURCES tone.cpp TESTS tests/tone_test.cpp)
# ear_dsp: its dB to factor conversion, the highest frequency a type plays and the phase the instance keeps across a
# change and a start, in tone_spec.hpp.
target_link_libraries(ear_node_tone PUBLIC ear_dsp)
