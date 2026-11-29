# Essai de déterminisme, compilable seul pour Linux comme pour Android. Voir
# tools/determinism/check.sh, qui compare les deux.
cmake_minimum_required(VERSION 3.22)
project(determinism LANGUAGES C CXX)
set(CMAKE_CXX_STANDARD 20)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
set(ROOT ${CMAKE_CURRENT_SOURCE_DIR}/../..)

# Mêmes versions que le CMakeLists.txt du jeu.
include(FetchContent)
FetchContent_Declare(glm
  URL https://github.com/g-truc/glm/archive/refs/tags/1.0.3.tar.gz
  SOURCE_SUBDIR _none DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_Declare(stb
  URL https://github.com/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
  SOURCE_SUBDIR _none DOWNLOAD_EXTRACT_TIMESTAMP TRUE)
FetchContent_MakeAvailable(glm stb)

add_executable(determinism main.cpp
  ${ROOT}/src/sim/track.cpp ${ROOT}/src/sim/world.cpp ${ROOT}/src/sim/content.cpp ${ROOT}/src/sim/session.cpp
  ${ROOT}/src/sim/replay.cpp ${ROOT}/src/music/analysis.cpp ${ROOT}/src/third_party/stb_vorbis.cpp)
target_include_directories(determinism PRIVATE ${ROOT}/src)
target_include_directories(determinism SYSTEM PRIVATE ${glm_SOURCE_DIR} ${stb_SOURCE_DIR})
target_compile_definitions(determinism PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
# Mêmes réglages que la bibliothèque sim du jeu.
target_compile_options(determinism PRIVATE -ffp-contract=off)

# Le vérificateur du classement, pour comparer aussi le décompte du score.
add_executable(verify ${ROOT}/tools/verify.cpp
  ${ROOT}/src/sim/track.cpp ${ROOT}/src/sim/world.cpp ${ROOT}/src/sim/content.cpp ${ROOT}/src/sim/session.cpp
  ${ROOT}/src/sim/replay.cpp ${ROOT}/src/music/analysis.cpp)
target_include_directories(verify PRIVATE ${ROOT}/src)
target_include_directories(verify SYSTEM PRIVATE ${glm_SOURCE_DIR})
target_compile_definitions(verify PRIVATE GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_compile_options(verify PRIVATE -ffp-contract=off)
