# ear_node_player: the "player" node type (docs/node-types.md#player), which plays audio files from the media folder
# (docs/writing-a-node-type.md#the-media-folder), decoded by FFmpeg's libavformat and libavcodec and resampled to the
# graph rate by libswresample. The only package that links FFmpeg, privately; no FFmpeg type crosses its headers.
ear_node_type(
	SOURCES
		decoder.cpp
		player.cpp
		programme.cpp
		track.cpp
	TESTS
		tests/programme_test.cpp
		tests/track_test.cpp
		tests/type_test.cpp)
target_link_libraries(ear_node_player PRIVATE PkgConfig::AVFORMAT PkgConfig::AVCODEC PkgConfig::SWRESAMPLE
	PkgConfig::AVUTIL)

if(BUILD_TESTS)
	# Its private headers by path; libsndfile to write the test tracks (WAV, FLAC, Ogg Vorbis, MP3) it then decodes, and
	# FFmpeg to write the AAC one in an MP4, which libsndfile cannot.
	target_include_directories(ear_node_player_tests PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}")
	target_link_libraries(ear_node_player_tests PRIVATE PkgConfig::SNDFILE PkgConfig::AVFORMAT PkgConfig::AVCODEC
		PkgConfig::AVUTIL ear_temp_folder)
endif()
