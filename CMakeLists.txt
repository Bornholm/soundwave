cmake_minimum_required(VERSION 3.22)
project(soundwave LANGUAGES C CXX ASM)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

# Windows : tout est lié en statique, le jeu tient dans un seul exécutable
# sans DLL de MinGW à côté.
if(WIN32)
  add_link_options(-static)
  # printf de MinGW plutôt que celui de Windows, qui ignore %zu et %lld.
  add_compile_definitions(__USE_MINGW_ANSI_STDIO=1)
endif()

# Pas de multiplication-addition fusionnée, dans tout le projet : les
# processeurs ARM la font, pas ceux de nos serveurs, et l'écart s'amplifie au
# fil d'une course. Sans elle, la simulation et le décompte du score rendent le
# même résultat au bit près partout, ce qui permet au serveur du classement de
# rejouer une course faite sur un téléphone.
add_compile_options(-ffp-contract=off)

include(FetchContent)

# Dépendances épinglées, téléchargées en archives : bien plus rapide qu'un
# clone git. SOURCE_SUBDIR pointe sur un dossier absent pour récupérer les
# sources sans exécuter le CMake du projet amont.
set(GH https://github.com)
FetchContent_Declare(vulkan_headers
  URL ${GH}/KhronosGroup/Vulkan-Headers/archive/refs/tags/vulkan-sdk-1.4.357.0.tar.gz
  SOURCE_SUBDIR _none)
FetchContent_Declare(volk
  URL ${GH}/zeux/volk/archive/refs/tags/vulkan-sdk-1.4.357.0.tar.gz
  SOURCE_SUBDIR _none)
FetchContent_Declare(vma
  URL ${GH}/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v3.5.0.tar.gz
  SOURCE_SUBDIR _none)
FetchContent_Declare(glm
  URL ${GH}/g-truc/glm/archive/refs/tags/1.0.3.tar.gz
  SOURCE_SUBDIR _none)
FetchContent_Declare(stb
  URL ${GH}/nothings/stb/archive/6b5799bae8a1fe3792691ef4b72ae26434c3e799.tar.gz
  SOURCE_SUBDIR _none)
# Décodeurs MP3 et FLAC, du domaine public.
FetchContent_Declare(dr_libs
  URL ${GH}/mackron/dr_libs/archive/e381981afa52800b9a3864df548353ff67252fbc.tar.gz
  SOURCE_SUBDIR _none)
# AAC et M4A : FAAD2 décode l'AAC (GPL-2.0 ou ultérieure), minimp4 lit le
# conteneur MP4 (domaine public).
FetchContent_Declare(faad2
  URL ${GH}/knik0/faad2/archive/refs/tags/2.11.4.tar.gz
  URL_HASH SHA256=ee479ccbae4a8387ab696e6f21a481bd83fe3881471cafa81b4ae59d7d3aed43
  SOURCE_SUBDIR _none)
FetchContent_Declare(minimp4
  URL ${GH}/lieff/minimp4/archive/65fab0a062c3cd5befd98ecbaa890108cd45c226.tar.gz
  URL_HASH SHA256=da162001d8b48557c9d8cb5bc34f4cecd0f67e5e81a59236057c58c6dbca3ae9
  SOURCE_SUBDIR _none)
# Empreinte acoustique des morceaux du joueur, pour reconnaître un même morceau
# quel que soit son encodage : Chromaprint (MIT) et KissFFT (BSD). Le
# rééchantillonneur d'FFmpeg qu'il embarque n'est pas compilé : le jeu lui
# donne directement du 11 025 Hz.
FetchContent_Declare(chromaprint
  URL ${GH}/acoustid/chromaprint/archive/refs/tags/v1.6.2.tar.gz
  URL_HASH SHA256=7f92ea1141429b43f695a1ba56d5058132f89fae5f137ce705afc57734f6b5fa
  SOURCE_SUBDIR _none)
FetchContent_MakeAvailable(vulkan_headers volk vma glm stb dr_libs faad2 minimp4 chromaprint)

# SDL est compilé avec le jeu sur Android, et sur Linux quand le système ne
# fournit pas SDL3 : l'exécutable l'embarque alors en statique.
# SOUNDWAVE_SDL_ARCHIVE peut désigner une archive déjà téléchargée.
if(ANDROID OR WIN32)
  set(BUNDLED_SDL_DEFAULT ON)
else()
  set(BUNDLED_SDL_DEFAULT OFF)
endif()
option(SOUNDWAVE_BUNDLED_SDL "Compiler SDL3 avec le jeu" ${BUNDLED_SDL_DEFAULT})
if(SOUNDWAVE_BUNDLED_SDL)
  set(SOUNDWAVE_SDL_ARCHIVE "https://www.libsdl.org/release/SDL3-3.4.16.tar.gz"
      CACHE STRING "Archive des sources de SDL3")
  FetchContent_Declare(SDL3 URL ${SOUNDWAVE_SDL_ARCHIVE}
    URL_HASH SHA256=7322236cd12090c3eb40b9728be4d49c76f66ad17d04369584d4ecad5cf77c68)
  set(SDL_SHARED ${ANDROID} CACHE BOOL "" FORCE)
  if(ANDROID)
    set(SDL_STATIC OFF CACHE BOOL "" FORCE)
  else()
    set(SDL_STATIC ON CACHE BOOL "" FORCE)
  endif()
  set(SDL_TEST_LIBRARY OFF CACHE BOOL "" FORCE)
  FetchContent_MakeAvailable(SDL3)
else()
  find_package(SDL3 3.2 REQUIRED CONFIG)
endif()

# Bibliothèques tierces compilées sans avertissements.
add_library(third_party STATIC
  ${volk_SOURCE_DIR}/volk.c
  src/third_party/vma.cpp
  src/third_party/stb.cpp
  src/third_party/stb_vorbis.cpp
  src/third_party/dr_libs.cpp)
target_include_directories(third_party SYSTEM PUBLIC
  ${vulkan_headers_SOURCE_DIR}/include
  ${volk_SOURCE_DIR}
  ${vma_SOURCE_DIR}/include
  ${glm_SOURCE_DIR}
  ${stb_SOURCE_DIR}
  ${dr_libs_SOURCE_DIR})
target_compile_definitions(third_party PUBLIC
  VK_NO_PROTOTYPES
  VMA_STATIC_VULKAN_FUNCTIONS=0
  VMA_DYNAMIC_VULKAN_FUNCTIONS=0
  GLM_FORCE_DEPTH_ZERO_TO_ONE
  GLM_FORCE_RADIANS
  GLM_ENABLE_EXPERIMENTAL)
target_compile_options(third_party PRIVATE -w)
set_target_properties(third_party PROPERTIES POSITION_INDEPENDENT_CODE ON)

# FAAD2 compilé à part, avec les réglages de son propre CMake : virgule
# flottante, sans DRM (la radio numérique), avec la compression de dynamique.
file(GLOB FAAD2_SOURCES ${faad2_SOURCE_DIR}/libfaad/*.c)
add_library(faad2 STATIC ${FAAD2_SOURCES} src/third_party/minimp4.c)
target_include_directories(faad2 PRIVATE ${faad2_SOURCE_DIR}/libfaad)
target_include_directories(faad2 SYSTEM PUBLIC ${faad2_SOURCE_DIR}/include ${minimp4_SOURCE_DIR})
target_compile_definitions(faad2 PRIVATE
  HAVE_INTTYPES_H=1 HAVE_MEMCPY=1 HAVE_STRING_H=1 HAVE_STRINGS_H=1
  HAVE_SYS_STAT_H=1 HAVE_SYS_TYPES_H=1 HAVE_LRINTF=1 APPLY_DRC
  PACKAGE_VERSION="2.11.4")
target_compile_options(faad2 PRIVATE -w)
set_target_properties(faad2 PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(NOT WIN32)
  target_link_libraries(faad2 PUBLIC m)
endif()

set(CP ${chromaprint_SOURCE_DIR}/src)
add_library(chromaprint STATIC
  ${CP}/chromaprint.cpp ${CP}/audio_processor.cpp ${CP}/chroma.cpp ${CP}/chroma_resampler.cpp
  ${CP}/chroma_filter.cpp ${CP}/spectrum.cpp ${CP}/fft.cpp ${CP}/fingerprinter.cpp
  ${CP}/image_builder.cpp ${CP}/simhash.cpp ${CP}/silence_remover.cpp
  ${CP}/fingerprint_calculator.cpp ${CP}/fingerprint_compressor.cpp
  ${CP}/fingerprint_decompressor.cpp ${CP}/fingerprinter_configuration.cpp
  ${CP}/fingerprint_matcher.cpp ${CP}/utils/base64.cpp ${CP}/fft_lib_kissfft.cpp
  ${CP}/3rdparty/kissfft/kiss_fft.c ${CP}/3rdparty/kissfft/kiss_fftr.c)
file(WRITE ${CMAKE_BINARY_DIR}/chromaprint/config.h "#define HAVE_ROUND 1\n#define HAVE_LRINTF 1\n#define USE_KISSFFT 1\n")
target_include_directories(chromaprint PRIVATE ${CMAKE_BINARY_DIR}/chromaprint ${CP} ${CP}/3rdparty/kissfft)
target_include_directories(chromaprint SYSTEM PUBLIC ${CP})
target_compile_definitions(chromaprint PRIVATE HAVE_CONFIG_H _USE_MATH_DEFINES __STDC_LIMIT_MACROS __STDC_CONSTANT_MACROS kiss_fft_scalar=float)
target_compile_definitions(chromaprint PUBLIC CHROMAPRINT_NODLL)
target_compile_options(chromaprint PRIVATE -w)
set_target_properties(chromaprint PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Shaders : GLSL compilé en SPIR-V au build, puis inclus dans le binaire sous
# forme de tableaux C. Aucun fichier de shader à charger à l'exécution.
if(ANDROID)
  find_program(GLSLC glslc HINTS ${ANDROID_NDK}/shader-tools/linux-x86_64 REQUIRED NO_CMAKE_FIND_ROOT_PATH)
else()
  find_program(GLSLC glslc REQUIRED)
endif()

set(SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${SHADER_OUT_DIR})
file(GLOB SHADER_SOURCES CONFIGURE_DEPENDS
  ${CMAKE_SOURCE_DIR}/shaders/*.vert
  ${CMAKE_SOURCE_DIR}/shaders/*.frag)
set(SHADER_OUTPUTS)
foreach(src ${SHADER_SOURCES})
  get_filename_component(name ${src} NAME)
  string(REPLACE "." "_" sym ${name})
  set(out ${SHADER_OUT_DIR}/${sym}.inc)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${GLSLC} --target-env=vulkan1.1 -O -mfmt=c
            -I ${CMAKE_SOURCE_DIR}/shaders -MD -MF ${out}.d -o ${out} ${src}
    DEPENDS ${src}
    DEPFILE ${out}.d
    COMMENT "glslc ${name}"
    VERBATIM)
  list(APPEND SHADER_OUTPUTS ${out})
endforeach()
# Polices incluses dans le binaire de la même façon.
foreach(font Orbitron-Medium.ttf Orbitron-Bold.ttf)
  set(out ${SHADER_OUT_DIR}/${font}.inc)
  add_custom_command(
    OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND} -DINPUT=${CMAKE_SOURCE_DIR}/assets/fonts/${font} -DOUTPUT=${out}
            -P ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    DEPENDS ${CMAKE_SOURCE_DIR}/assets/fonts/${font} ${CMAKE_SOURCE_DIR}/cmake/embed.cmake
    COMMENT "embed ${font}"
    VERBATIM)
  list(APPEND SHADER_OUTPUTS ${out})
endforeach()
add_custom_target(shaders DEPENDS ${SHADER_OUTPUTS})

# Musique : les fichiers Ogg entrent dans le binaire par une directive
# d'assembleur, sans conversion en texte.
set(MUSIC_DIR ${CMAKE_SOURCE_DIR}/assets/music)
set(PARTITION_DIR ${CMAKE_SOURCE_DIR}/assets/partitions)
set(MUSIC_ASM ${CMAKE_BINARY_DIR}/generated/music.S)
configure_file(cmake/music.S.in ${MUSIC_ASM} @ONLY)
# Le thème des menus, puis trois morceaux par coupe. Même ordre que music.S.in.
set(MUSIC_FILES "")
foreach(name theme neon canyon station fonderie chaine fourneau fosse meduse leviathan)
  list(APPEND MUSIC_FILES "${MUSIC_DIR}/${name}.ogg")
  if(NOT name STREQUAL theme)
    list(APPEND MUSIC_FILES "${PARTITION_DIR}/${name}.bin")
  endif()
endforeach()
set_source_files_properties(${MUSIC_ASM} PROPERTIES OBJECT_DEPENDS "${MUSIC_FILES}")

# La simulation ne dépend ni de Vulkan ni de SDL : elle se compile et se teste
# seule.
add_library(sim STATIC src/sim/track.cpp src/sim/world.cpp src/sim/content.cpp src/sim/session.cpp src/sim/replay.cpp)
target_include_directories(sim PUBLIC src)
target_link_libraries(sim PUBLIC music)
target_include_directories(sim SYSTEM PUBLIC ${glm_SOURCE_DIR})
target_compile_definitions(sim PUBLIC GLM_FORCE_DEPTH_ZERO_TO_ONE GLM_FORCE_RADIANS GLM_ENABLE_EXPERIMENTAL)
target_compile_options(sim PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
set_target_properties(sim PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Réseau local : ne dépend que de la simulation et des sockets, POSIX ou
# Winsock (src/net/sock.h).
add_library(net STATIC src/net/net.cpp src/net/share.cpp)
target_link_libraries(net PUBLIC sim)
if(WIN32)
  target_link_libraries(net PUBLIC ws2_32 iphlpapi)
endif()
target_compile_options(net PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
set_target_properties(net PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Analyse audio : du morceau à la partition qui sert à générer la piste. Sans
# SDL ni rendu, comme la simulation.
add_library(music STATIC src/music/analysis.cpp)
target_include_directories(music PUBLIC src)
target_compile_options(music PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
set_target_properties(music PROPERTIES POSITION_INDEPENDENT_CODE ON)

# Décodage des fichiers audio, à part : il dépend de stb_vorbis.
add_library(music_decode STATIC src/music/decode.cpp src/music/fingerprint.cpp)
target_include_directories(music_decode SYSTEM PRIVATE ${stb_SOURCE_DIR} ${dr_libs_SOURCE_DIR})
target_link_libraries(music_decode PUBLIC music PRIVATE third_party faad2 chromaprint)
target_compile_options(music_decode PRIVATE -Wall -Wextra -fno-exceptions -fno-rtti)
set_target_properties(music_decode PROPERTIES POSITION_INDEPENDENT_CODE ON)

if(NOT ANDROID)
  enable_testing()
  add_executable(net_tests tests/net_tests.cpp)
  target_link_libraries(net_tests PRIVATE net)
  add_test(NAME net COMMAND net_tests)
  add_executable(sim_tests tests/sim_tests.cpp src/game/synth.cpp)
  target_link_libraries(sim_tests PRIVATE sim)
  add_test(NAME sim COMMAND sim_tests)
  add_executable(core_tests tests/core_tests.cpp src/core/json.cpp)
  target_include_directories(core_tests PRIVATE src)
  add_test(NAME core COMMAND core_tests)
  add_executable(music_tests tests/music_tests.cpp)
  target_link_libraries(music_tests PRIVATE music music_decode)
  target_compile_definitions(music_tests PRIVATE SOUNDWAVE_TEST_DATA="${CMAKE_SOURCE_DIR}/tests/data" SOUNDWAVE_ASSETS="${CMAKE_SOURCE_DIR}/assets")
  add_test(NAME music COMMAND music_tests)
  # Une course enregistrée doit toujours redonner le même résultat. Si ce test
  # échoue, un changement modifie l'issue des courses : augmenter
  # sim::kRulesVersion, puis régénérer tests/data/neon.swrp et son résultat
  # avec « soundwave --headless --track 0 --replay-out » et build/verify.
  add_test(NAME replay COMMAND ${CMAKE_COMMAND}
    "-DEMULATOR=${CMAKE_CROSSCOMPILING_EMULATOR}"
    -DVERIFY=$<TARGET_FILE:verify>
    -DREPLAY=${CMAKE_SOURCE_DIR}/tests/data/neon.swrp
    -DPARTITION=${CMAKE_SOURCE_DIR}/assets/partitions/neon.bin
    -DEXPECTED=${CMAKE_SOURCE_DIR}/tests/data/neon.verify.json
    -P ${CMAKE_SOURCE_DIR}/cmake/check-replay.cmake)
  add_executable(analyze tools/analyze.cpp)
  target_link_libraries(analyze PRIVATE music_decode third_party)
  # Vérificateur du classement en ligne : rejoue une course à partir de son
  # journal et recalcule son score. Le serveur l'appelle pour chaque envoi.
  add_executable(verify tools/verify.cpp)
  target_link_libraries(verify PRIVATE sim)
  add_executable(balance tools/balance.cpp)
  target_link_libraries(balance PRIVATE sim music_decode)
  target_compile_definitions(balance PRIVATE SOUNDWAVE_MUSIC_DIR="${CMAKE_SOURCE_DIR}/assets/music")
  add_test(NAME balance COMMAND balance)
endif()

set(GAME_SOURCES
  src/main.cpp
  src/core/log.cpp
  src/core/update.cpp
  src/core/http.cpp
  src/core/json.cpp
  src/gfx/gpu.cpp
  src/gfx/swapchain.cpp
  src/gfx/pipeline.cpp
  src/gfx/renderer.cpp
  src/game/records.cpp
  src/game/ghost.cpp
  src/game/tutorial.cpp
  src/gfx/capture.cpp
  src/gfx/mesh.cpp
  src/gfx/geometry.cpp
  src/gfx/hud.cpp
  src/game/hud.cpp
  src/game/input.cpp
  src/game/synth.cpp
  src/game/audio.cpp
  src/game/music.cpp
  src/game/songs.cpp
  src/game/i18n.cpp
  src/game/settings.cpp
  ${MUSIC_ASM}
  src/game/race.cpp
  src/game/weather.cpp
  src/game/online.cpp
  src/game/signin.cpp
  src/game/app_online.cpp
  src/game/countries.cpp
  src/game/ui.cpp
  src/game/app.cpp)

if(ANDROID)
  # SDL charge le jeu comme bibliothèque partagée nommée "main".
  add_library(main SHARED ${GAME_SOURCES})
  set(GAME_TARGET main)
elseif(WIN32)
  # Sous-système graphique : pas de console qui s'ouvre avec le jeu.
  enable_language(RC)
  add_executable(soundwave WIN32 ${GAME_SOURCES} assets/windows/soundwave.rc)
  # Recherche de mise à jour : client HTTPS fourni par Windows.
  target_link_libraries(soundwave PRIVATE winhttp)
  set(GAME_TARGET soundwave)
else()
  add_executable(soundwave ${GAME_SOURCES})
  # Recherche de mise à jour : libcurl est chargée à la demande par dlopen.
  target_link_libraries(soundwave PRIVATE ${CMAKE_DL_LIBS})
  set(GAME_TARGET soundwave)
endif()

# Version affichée dans le menu principal. Elle vient, dans l'ordre, de
# -DSOUNDWAVE_VERSION, de la variable d'environnement du même nom, puis de
# git describe. Elle est relue à chaque configuration.
set(SOUNDWAVE_VERSION "" CACHE STRING "Version affichée dans le menu principal")
set(GAME_VERSION "${SOUNDWAVE_VERSION}")
if(GAME_VERSION STREQUAL "" AND DEFINED ENV{SOUNDWAVE_VERSION})
  set(GAME_VERSION "$ENV{SOUNDWAVE_VERSION}")
endif()
if(GAME_VERSION STREQUAL "")
  find_package(Git QUIET)
  if(Git_FOUND)
    execute_process(
      COMMAND ${GIT_EXECUTABLE} describe --tags --always --dirty
      WORKING_DIRECTORY ${CMAKE_SOURCE_DIR}
      OUTPUT_VARIABLE GAME_VERSION
      OUTPUT_STRIP_TRAILING_WHITESPACE
      ERROR_QUIET)
  endif()
endif()
if(GAME_VERSION MATCHES "^[0-9]+\\.")
  set(GAME_VERSION "v${GAME_VERSION}")
endif()
message(STATUS "Version du jeu : ${GAME_VERSION}")
set_source_files_properties(src/game/app.cpp PROPERTIES
  COMPILE_DEFINITIONS "SOUNDWAVE_VERSION=\"${GAME_VERSION}\"")

# Adresse du serveur du classement en ligne : -DSOUNDWAVE_SERVER_URL, ou la
# variable d'environnement du même nom, ou le serveur de test.
set(SOUNDWAVE_SERVER_URL "" CACHE STRING "Adresse du serveur du classement")
set(SERVER_URL "${SOUNDWAVE_SERVER_URL}")
if(SERVER_URL STREQUAL "" AND DEFINED ENV{SOUNDWAVE_SERVER_URL})
  set(SERVER_URL "$ENV{SOUNDWAVE_SERVER_URL}")
endif()
if(SERVER_URL STREQUAL "")
  set(SERVER_URL "https://soundwave.dev.lookingfora.name")
endif()
string(REGEX REPLACE "/+$" "" SERVER_URL "${SERVER_URL}")
message(STATUS "Serveur du classement : ${SERVER_URL}")
set_source_files_properties(src/game/online.cpp PROPERTIES
  COMPILE_DEFINITIONS "SOUNDWAVE_SERVER_URL=\"${SERVER_URL}\";SOUNDWAVE_VERSION=\"${GAME_VERSION}\"")

add_dependencies(${GAME_TARGET} shaders)
target_include_directories(${GAME_TARGET} PRIVATE src ${SHADER_OUT_DIR})
target_link_libraries(${GAME_TARGET} PRIVATE net sim music_decode third_party SDL3::SDL3)
target_compile_options(${GAME_TARGET} PRIVATE
  -Wall -Wextra -Wno-missing-field-initializers -fno-exceptions -fno-rtti)
