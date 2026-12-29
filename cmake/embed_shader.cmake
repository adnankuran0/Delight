file(READ "${INPUT_FILE}" SHADER_CONTENT)
file(WRITE "${OUTPUT_FILE}"
"#pragma once\n\ninline constexpr const char kEmbeddedShaderSource[] = R\"DELIGHT_HLSL(\n${SHADER_CONTENT}\n)DELIGHT_HLSL\";\n"
)
