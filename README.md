# 🌋 Vulkan Starter App

## Getting started

You need a C++ compiler, a Vulkan 1.3 SDK and CMake to build this project.

This project uses C++20 standard and thus requires either of those compilers:
- GCC 10.X
- Clang 10
- Microsoft Visual Studio 2019

This is officially tested on *Windows* and *GNU/Linux platforms*, no *macOS* support yet.
If you have a working macOS solution of this code, consider submitting a PR so others
can build this example code without a hassle!

<ins>**1. Downloading the repository**</ins>

Start by cloning the repository with `git clone --depth 1 https://github.com/vladeemerr/vulkan-starter-app`

This repository does not contain any submodules, it utilizes CMake's `FetchContent` feature instead.

<ins>**2. Configuring the project**</ins>

Run either one of the CMake lines to download dependencies and configure the project:

```bash
cmake --preset debug       # for GNU/Linux (GCC/Clang)
cmake --preset msvc-debug  # for Windows (Visual Studio 2019)
cmake --preset mingw-debug # for Windows (MinGW)
```

If you wish to build in `release` mode, change `debug` to `release`.

If changes are made (added/removed files), or if you want to regenerate project files, rerun the command above.

<ins>**3. Building**</ins>

To build the project, use the line below. You are most likely using `debug` preset, so
the directory that will eventually contain your build files is named `build-debug`.

Likewise for `release` that directory will be named `build-release`

Run one those commands, depending on which preset you chose:

```bash
cmake --build build-debug --parallel # for debug
cmake --build build-release --parallel # for release
```

### Running

`build-*` directory will contain the executable in one of the subdirectories after successful build.

For `msvc-{debug|release}` builds output subdirectory is set to `Debug` or `Release` respectively.
For other configurations output subdirectory is set to `vulkan-starter-app`.

**Make sure your working directory is set to the project root!**
Project root is where this README file resides. Otherwise, the
code responsible for loading shaders or other resources from files will fail,
because relative paths are used.

### Compiling shaders

`CMakeLists.txt` has a build recipe for compiling shader files
along with an application. Look for a comment in this file to see
how to compile your shaders.

### Laboratory 2: camera and lighting (base assignment)

The regular truncated tetrahedron from laboratory 1 is rendered as triangles by
Vulkan with a depth buffer. Each vertex has a position and a procedurally computed
face normal. Shared corners are duplicated between faces to keep edges sharp.
Filled mode evaluates Blinn–Phong lighting in the fragment shader in world space;
wireframe uses a constant light-blue color so all edges remain visible:

`ambientColor * ambientIntensity * albedo + lightColor * lightIntensity * (albedo * max(N·L, 0) + specularColor * max(N·H, 0)^shininess)`

The specular term is zero when the face points away from the light. `L` points
toward the light, `V` toward the camera, and `H = normalize(L + V)`.

Use the ImGui panel to change:

- **View:** perspective/orthographic projection, wireframe with all 18 edges
  (including hidden ones, without triangulation diagonals), automatic rotation,
  zoom, and reset. Drag the scene with the left mouse button to rotate the model;
  scroll outside the ImGui panel to zoom. Zoom works in both projection modes.
- **Camera:** world position, pitch/yaw/roll, vertical field of view in degrees,
  near/far clipping planes, and reset. Initially the camera is at `(0,0,4)`,
  looking along `-Z`, with `+Y` up. Rotations apply about X, then Y, then Z.
- **Directional light:** ray direction in world space, RGB color, and intensity.
  A zero direction uses `(0,0,-1)` as a fallback.
- **Ambient light:** RGB color and intensity.
- **Material:** albedo, specular color, and shininess. Separate face colors restore
  orange triangles and blue hexagons; albedo tints these colors. Disable this
  option for a uniform albedo across the solid.
- **Model:** rotation about X/Y/Z.

Only the base assignment is implemented: one directional source, ambient light,
and one material. All GPU parameters use a single uniform buffer and descriptor
set. Point lights, spotlights, separate scene/model descriptor sets, and light
visualization are outside this implementation.

`glslc` must be available when configuring CMake. Both lighting shaders compile
as part of the build; their paths are resolved relative to the configured source
directory, so the executable may be launched from another working directory.

```bash
cmake --preset debug
cmake --build build-debug --parallel
./build-debug/vulkan-starter-app
```

The standalone geometry test checks face regularity, planarity, outward winding,
edge lengths, closed topology, and rotation:

```bash
c++ -std=c++20 -Wall -Wextra -Isource tests/tetrahedron_test.cpp source/tetrahedron.cpp -o /tmp/tetrahedron-test
/tmp/tetrahedron-test
```

### Laboratory 3: texture mapping (base assignment, grade 3)

The same truncated tetrahedron uses one shared albedo image, `assets/albedo.png`,
loaded from disk with the vendored stb_image library (upstream revision
`31c1ad37456438565541f4919958214b6e762fb4`; license is included in its header).
The original tile image is supplied with the project. No network access is needed
for the image decoder. Texture and shader paths are fixed at CMake configuration,
so launching from a different working directory is supported.

UV coordinates are generated by planar projection into an orthonormal basis on
each face. Corners are duplicated between faces to preserve sharp normals and UV
seams. A single sRGB image and linear sampler supply albedo to the existing
Blinn–Phong calculation, without animation or special sampling effects.

The single descriptor set contains binding 0 (`UNIFORM_BUFFER_DYNAMIC`) and
binding 1 (`COMBINED_IMAGE_SAMPLER`). The model slot is aligned to
`minUniformBufferOffsetAlignment`; its dynamic offset is passed when binding the
set. This variant has one model, so the buffer contains one slot and the offset is
zero. Object properties use uniforms; no push constants are used.

Vertex and index buffers require `DEVICE_LOCAL` memory and are populated through
host-visible staging buffers with GPU copy commands and transfer barriers. The
texture is uploaded similarly, then transitioned to shader-read layout. Staging
resources are released after upload completion.

Camera, projections, lighting, model rotation, zoom, and the complete edge-only
wireframe from previous labs remain available. **Texture albedo** is enabled by
default. Disable it to use the previous material color and **Separate face colors**.
The wireframe retains its constant color. Texture selection, animated sampling,
specular textures, and emissive textures are outside the base assignment.

### Laboratory 4: shadow mapping (base assignment)

The directional light casts a shadow from the tetrahedron onto the floor. Each
frame starts with a Vulkan 1.3 Dynamic Rendering pass that uses a vertex-only
pipeline to fill a 2048 × 2048 depth image. A LookAt view and an orthographic
projection define the light's view of the scene. The lighting shader samples
the result with a `sampler2DShadow` and a strict less-than comparison. Shadowed
fragments retain ambient light.

The **Shadow map** section in ImGui controls the square projection's width and
the constant and slope-scaled depth biases. Drag the model or change **Ray
direction** to see the shadow move. In wireframe mode, the model keeps all 18
edges visible and its solid geometry continues to cast a shadow on the floor.
In the orthographic camera mode, tilt the camera down to see the floor.
