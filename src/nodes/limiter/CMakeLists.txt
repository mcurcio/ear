# ear_node_limiter: the "limiter" node type, a brickwall ceiling with lookahead on every channel, its ceiling, release
# and link live, its lookahead a change in place that declares the new latency, its channel count a reshape in place
# (docs/node-types.md#limiter).
ear_node_type(SOURCES limiter.cpp TESTS tests/limiter_test.cpp)
# ear_dsp: its lookahead lines, tap crossfade and sliding minima, kept by the instance across a change and a start, in
# limiter_spec.hpp.
target_link_libraries(ear_node_limiter PUBLIC ear_dsp)
