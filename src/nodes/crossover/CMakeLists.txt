# ear_node_crossover: the "crossover" node type, a Linkwitz-Riley split of every channel into low and high, its frequency
# and slope live, its channel count a reshape in place (docs/node-types.md#crossover).
ear_node_type(SOURCES crossover.cpp TESTS tests/crossover_test.cpp)
# ear_dsp: its Linkwitz-Riley split and the state the instance keeps across a change and a start, in crossover_spec.hpp.
target_link_libraries(ear_node_crossover PUBLIC ear_dsp)
