set(TARGET_NAME GlareEngine)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

file(GLOB ENGINE_RESOURCE CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/Resource/GlareEngine.rc)
file(GLOB DEPENDENCES_SOURCES CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/Dependences/include/)
file(GLOB_RECURSE SHADER_SOURCES CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/Shaders/*.hlsl)
file(GLOB_RECURSE SHADER_HEAD CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/Shaders/*.hlsli)
list(FILTER SHADER_SOURCES EXCLUDE REGEX "TerrainNoiseCS\\.hlsl$")
file(GLOB_RECURSE HEADER_FILES CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/*.h)
file(GLOB_RECURSE SOURCE_FILES CONFIGURE_DEPENDS ${ENGINE_ROOT_DIR}/*.cpp)
file(GLOB_RECURSE PACKAGE_FILES CONFIGURE_DEPENDS ${GLAREENGINE_ROOT_DIR}/packages/*.h)

find_package(Vulkan QUIET)
option(GLARE_ENABLE_VULKAN "Build Vulkan rendering and D3D12 interop" ${Vulkan_FOUND})
if(GLARE_ENABLE_VULKAN)
    find_package(Vulkan REQUIRED)
    find_program(GLARE_SPIRV_DXC dxc HINTS "$ENV{VULKAN_SDK}/Bin")
    if(NOT GLARE_SPIRV_DXC)
        message(FATAL_ERROR "Vulkan requires a SPIR-V capable DXC from the Vulkan SDK")
    endif()
else()
    list(FILTER SOURCE_FILES EXCLUDE REGEX "/EngineCore/RHI/(Vulkan|Interop)/")
endif()

source_group(TREE "${ENGINE_ROOT_DIR}" FILES ${ENGINE_RESOURCE} ${DEPENDENCES_SOURCES} ${HEADER_FILES} ${SOURCE_FILES} ${SHADER_SOURCES} ${SHADER_HEAD})
source_group(TREE "${GLAREENGINE_ROOT_DIR}" FILES ${PACKAGE_FILES})

set(shaderPath "${ENGINE_ROOT_DIR}/Shaders")
file(MAKE_DIRECTORY ${shaderPath}/CompiledShaders)

set_source_files_properties(${SHADER_SOURCES} PROPERTIES VS_SHADER_MODEL "6.6")
set_source_files_properties(${SHADER_SOURCES} PROPERTIES VS_SHADER_VARIABLE_NAME "g_p%(Filename)")
set_source_files_properties(${SHADER_SOURCES} PROPERTIES VS_SHADER_OUTPUT_HEADER_FILE "${shaderPath}\\CompiledShaders\\%(Filename).h")
set_source_files_properties(${SHADER_SOURCES} PROPERTIES VS_SHADER_FLAGS "/Zi -Qembed_debug /Od -HV 2021")

file(GLOB_RECURSE VS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*VS.hlsl)
set_source_files_properties(${VS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Vertex)

file(GLOB_RECURSE PS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*PS.hlsl)
set_source_files_properties(${PS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Pixel)

file(GLOB_RECURSE GS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*GS.hlsl)
set_source_files_properties(${GS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Geometry VS_TOOL_OVERRIDE "none")

file(GLOB_RECURSE HS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*HS.hlsl)
set_source_files_properties(${HS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Hull VS_TOOL_OVERRIDE "none")

file(GLOB_RECURSE DS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*DS.hlsl)
set_source_files_properties(${DS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Domain VS_TOOL_OVERRIDE "none")

# Keep the FFT, water shading and volume integration optimized in both configurations.
file(GLOB OCEAN_SHADERS CONFIGURE_DEPENDS ${shaderPath}/Ocean/*.hlsl)
file(GLOB ATMOSPHERE_SHADERS CONFIGURE_DEPENDS ${shaderPath}/Atmosphere/*.hlsl)
file(GLOB CLOUD_SHADERS CONFIGURE_DEPENDS ${shaderPath}/VolumetricClouds/*.hlsl)
file(GLOB GRASS_SHADERS CONFIGURE_DEPENDS ${shaderPath}/Grass/*.hlsl)
set_source_files_properties(${ATMOSPHERE_SHADERS} ${OCEAN_SHADERS} ${CLOUD_SHADERS} ${GRASS_SHADERS} PROPERTIES VS_SHADER_FLAGS "/Zi -Qembed_debug /O3 -HV 2021")

# Manually compile HS/DS shaders with dxc (FXCompile in VS fails for Hull/Domain with SM 6.6)
set(DXC_PATH "${GLAREENGINE_ROOT_DIR}/packages/dxc_2023_08_14/bin/x64/dxc.exe")
set(COMPILED_SHADER_DIR "${shaderPath}/CompiledShaders")

add_custom_command(
    OUTPUT "${COMPILED_SHADER_DIR}/TerrainClipmapHS.h"
    COMMAND ${DXC_PATH} -T hs_6_6 -E main -HV 2021 -Zi -Qembed_debug -Od
            -Fh "${COMPILED_SHADER_DIR}/TerrainClipmapHS.h"
            -Vn g_pTerrainClipmapHS
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapHS.hlsl"
            -I "${ENGINE_ROOT_DIR}/Shaders"
    DEPENDS "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapHS.hlsl"
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainCommon.hlsli"
            "${ENGINE_ROOT_DIR}/Shaders/Misc/CommonResource.hlsli"
    COMMENT "Compiling TerrainClipmapHS.hlsl with dxc"
)

add_custom_command(
    OUTPUT "${COMPILED_SHADER_DIR}/TerrainClipmapDS.h"
    COMMAND ${DXC_PATH} -T ds_6_6 -E main -HV 2021 -Zi -Qembed_debug -Od
            -Fh "${COMPILED_SHADER_DIR}/TerrainClipmapDS.h"
            -Vn g_pTerrainClipmapDS
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapDS.hlsl"
            -I "${ENGINE_ROOT_DIR}/Shaders"
    DEPENDS "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapDS.hlsl"
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainCommon.hlsli"
            "${ENGINE_ROOT_DIR}/Shaders/Misc/CommonResource.hlsli"
    COMMENT "Compiling TerrainClipmapDS.hlsl with dxc"
)

add_custom_command(
    OUTPUT "${COMPILED_SHADER_DIR}/TerrainClipmapShadowDS.h"
    COMMAND ${DXC_PATH} -T ds_6_6 -E main -HV 2021 -Zi -Qembed_debug -Od
            -Fh "${COMPILED_SHADER_DIR}/TerrainClipmapShadowDS.h"
            -Vn g_pTerrainClipmapShadowDS
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapShadowDS.hlsl"
            -I "${ENGINE_ROOT_DIR}/Shaders"
    DEPENDS "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainClipmapShadowDS.hlsl"
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainCommon.hlsli"
            "${ENGINE_ROOT_DIR}/Shaders/Misc/CommonResource.hlsli"
    COMMENT "Compiling TerrainClipmapShadowDS.hlsl with dxc"
)

add_custom_command(
    OUTPUT "${COMPILED_SHADER_DIR}/TerrainNoiseCS.h"
    COMMAND ${DXC_PATH} -T cs_6_6 -E main -HV 2021 -Zi -Qembed_debug -Od
            -Fh "${COMPILED_SHADER_DIR}/TerrainNoiseCS.h"
            -Vn g_pTerrainNoiseCS
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainNoiseCS.hlsl"
            -I "${ENGINE_ROOT_DIR}/Shaders"
    DEPENDS "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainNoiseCS.hlsl"
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainNoise.hlsli"
            "${ENGINE_ROOT_DIR}/Shaders/Terrain/TerrainCommon.hlsli"
            "${ENGINE_ROOT_DIR}/Shaders/Misc/CommonResource.hlsli"
    COMMENT "Compiling TerrainNoiseCS.hlsl with dxc"
)

file(GLOB_RECURSE CS_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/*CS.hlsl)
list(FILTER CS_SHADER_SOURCES EXCLUDE REGEX "TerrainNoiseCS\\.hlsl$")
set_source_files_properties(${CS_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Compute)

# Ray Tracing Shaders (lib_6_6)
file(GLOB_RECURSE RT_SHADER_SOURCES ${ENGINE_ROOT_DIR}/Shaders/DXR/*.hlsl)
set_source_files_properties(${RT_SHADER_SOURCES} PROPERTIES VS_SHADER_TYPE Library)

add_library(${TARGET_NAME} ${ENGINE_RESOURCE} ${HEADER_FILES} ${SOURCE_FILES} ${SHADER_SOURCES} ${SHADER_HEAD} ${PACKAGE_FILES}
    "${COMPILED_SHADER_DIR}/TerrainClipmapHS.h"
    "${COMPILED_SHADER_DIR}/TerrainClipmapDS.h"
    "${COMPILED_SHADER_DIR}/TerrainClipmapShadowDS.h"
    "${COMPILED_SHADER_DIR}/TerrainNoiseCS.h"
)

set(RHI_FILES ${SOURCE_FILES})
list(FILTER RHI_FILES INCLUDE REGEX "/(EngineCore/RHI|GraphicEffects/ModelViewer)/")
set_property(SOURCE ${RHI_FILES} APPEND PROPERTY COMPILE_DEFINITIONS
    GLARE_HAS_VULKAN=$<BOOL:${GLARE_ENABLE_VULKAN}>)
if(GLARE_ENABLE_VULKAN)
    set_property(SOURCE ${RHI_FILES} APPEND PROPERTY INCLUDE_DIRECTORIES
        "${Vulkan_INCLUDE_DIRS}" "${CMAKE_CURRENT_BINARY_DIR}")
    target_link_libraries(${TARGET_NAME} PRIVATE Vulkan::Vulkan delayimp)
    target_link_options(${TARGET_NAME} INTERFACE "/DELAYLOAD:vulkan-1.dll")
    foreach(stage IN ITEMS VS PS)
        string(TOLOWER "${stage}" profile)
        set(name "ModelViewer${stage}")
        set(source "${shaderPath}/ModelViewer/${name}.hlsl")
        set(header "${CMAKE_CURRENT_BINARY_DIR}/${name}.spv.h")
        add_custom_command(OUTPUT "${header}"
            COMMAND "${GLARE_SPIRV_DXC}" -spirv -fspv-target-env=vulkan1.3
                -T ${profile}_6_6 -E main -HV 2021 -Vn g_spv${name} -Fh "${header}" "${source}"
            DEPENDS "${source}" "${GLARE_SPIRV_DXC}"
            VERBATIM)
        target_sources(${TARGET_NAME} PRIVATE "${header}")
    endforeach()
endif()

add_custom_command(TARGET ${TARGET_NAME} COMMAND ${CMAKE_COMMAND} -E copy_directory ${GLAREENGINE_ROOT_DIR}/Resource
                                      ${GLAREENGINE_ROOT_DIR}/build/Resource)

set_target_properties("${TARGET_NAME}" PROPERTIES FOLDER "Engine")

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${GLAREENGINE_ROOT_DIR}/Resource>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${shaderPath}>)

  
target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${ENGINE_ROOT_DIR}/Dependences/include/DirectXTK12/Src/Shaders/Compiled>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${GLAREENGINE_ROOT_DIR}/packages/directxmesh_desktop_win10.2022.10.18.1/include>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${GLAREENGINE_ROOT_DIR}/packages/zlib-msvc-x64.1.2.11.8900/build/native/include>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${GLAREENGINE_ROOT_DIR}/packages/WinPixEventRuntime.1.0.220810001/Include/WinPixEventRuntime>)

target_include_directories(
    ${TARGET_NAME}
    PUBLIC $<BUILD_INTERFACE:${GLAREENGINE_ROOT_DIR}/packages/directxtex_desktop_win10.2022.10.18.1/include>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${ENGINE_ROOT_DIR}/Dependences/include>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${ENGINE_ROOT_DIR}/EngineCore>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${ENGINE_ROOT_DIR}/EngineEditor/ImgUIEditor>)

target_include_directories(
  ${TARGET_NAME}
  PUBLIC $<BUILD_INTERFACE:${ENGINE_ROOT_DIR}/GraphicEffects>)


