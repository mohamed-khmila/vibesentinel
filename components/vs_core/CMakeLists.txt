# vs_core: hardware-independent analytics library.
# Built as an ESP-IDF component when ESP_PLATFORM is set (idf.py build), and as
# a plain static library for host tests and the simulator (host/CMakeLists.txt).
set(VS_CORE_SRCS
    src/features.c
    src/autoencoder.c
    src/model_data.c
    src/health.c
    src/policy.c
    src/telemetry.c
    src/siggen.c
    src/pipeline.c
)

if(ESP_PLATFORM)
    idf_component_register(SRCS ${VS_CORE_SRCS} INCLUDE_DIRS include)
    target_compile_options(${COMPONENT_LIB} PRIVATE -Wall -Wextra -Werror)
else()
    add_library(vs_core STATIC ${VS_CORE_SRCS})
    target_include_directories(vs_core PUBLIC include)
    target_link_libraries(vs_core PUBLIC m)
    target_compile_options(vs_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
                           -Wno-sign-conversion -Werror)
endif()
