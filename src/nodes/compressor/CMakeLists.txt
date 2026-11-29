# ear_node_compressor: the "compressor" node type, a feed-forward compressor on every channel that ducks from its `key`
# input, every adjustment live but its channel count and `key`, which reshape it in place (docs/node-types.md#compressor).
ear_node_type(SOURCES compressor.cpp TESTS tests/compressor_test.cpp)
# ear_dsp: its gain computer and the gain reduction's followers, kept by the instance across a change and a start, in
# compressor_spec.hpp.
target_link_libraries(ear_node_compressor PUBLIC ear_dsp)
