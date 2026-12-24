# The camera's capture times, from wyvern-gnd's timing relay (air_times.hpp):
# included before the radio part, which reads them.
kestrel_module(latency FOLDERS wyvern/latency DEPS base
    SOURCES wyvern/latency/air_times.cpp)
