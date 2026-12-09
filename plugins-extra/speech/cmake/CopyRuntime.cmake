# Copies the plugin and the libraries it needs (whisper, ggml, its backends) from the build's
# bin folder into the folder users copy into w+'s "plugins" folder.
# cmake -DFROM=<bin/config> -DTO=<config/speech> -P CopyRuntime.cmake
file(MAKE_DIRECTORY "${TO}")
file(GLOB libraries "${FROM}/*.dll" "${FROM}/*.so" "${FROM}/*.so.*" "${FROM}/*.dylib")
foreach(library IN LISTS libraries)
    file(COPY "${library}" DESTINATION "${TO}")
endforeach()
