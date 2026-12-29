file(READ "${INPUT_FILE}" SHADER_CONTENT)
# Split at line boundaries to stay below MSVC's per-literal size limit.
string(REPLACE "\n" "\n)DELIGHT_HLSL\"\nR\"DELIGHT_HLSL(" SHADER_CONTENT "${SHADER_CONTENT}")
file(WRITE "${OUTPUT_FILE}"
"#pragma once\n\ninline constexpr const char kEmbeddedShaderSource[] = R\"DELIGHT_HLSL(${SHADER_CONTENT})DELIGHT_HLSL\";\n"
)
