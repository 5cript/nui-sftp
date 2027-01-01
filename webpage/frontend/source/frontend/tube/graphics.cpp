#include <frontend/tube/graphics.hpp>

#include <nui/frontend/api/console.hpp>

namespace NuiSftpPage::Tube
{
    namespace
    {
        std::optional<Shader> compile(GLenum kind, std::string const& source)
        {
            Shader shader{glCreateShader(kind)};
            auto const* const text = source.c_str();
            glShaderSource(shader.name(), 1, &text, nullptr);
            glCompileShader(shader.name());

            GLint compiled = GL_FALSE;
            glGetShaderiv(shader.name(), GL_COMPILE_STATUS, &compiled);
            if (compiled == GL_TRUE)
                return shader;

            // A lost context refuses everything. That is no error of the shader.
            GLint length = 0;
            glGetShaderiv(shader.name(), GL_INFO_LOG_LENGTH, &length);
            if (length > 0)
            {
                std::string log(static_cast<std::size_t>(length), '\0');
                glGetShaderInfoLog(shader.name(), length, nullptr, log.data());
                Nui::WebApi::Console::error("a shader of the tube does not compile: " + log);
            }
            return std::nullopt;
        }
    }

    Buffer makeBuffer()
    {
        GLuint name = 0u;
        glGenBuffers(1, &name);
        return Buffer{name};
    }

    VertexArray makeVertexArray()
    {
        GLuint name = 0u;
        glGenVertexArrays(1, &name);
        return VertexArray{name};
    }

    Texture makeTexture()
    {
        GLuint name = 0u;
        glGenTextures(1, &name);
        return Texture{name};
    }

    std::optional<Program> makeProgram(std::string const& vertexSource, std::string const& fragmentSource)
    {
        auto const vertexShader = compile(GL_VERTEX_SHADER, vertexSource);
        auto const fragmentShader = compile(GL_FRAGMENT_SHADER, fragmentSource);
        if (!vertexShader || !fragmentShader)
            return std::nullopt;

        Program program{glCreateProgram()};
        glAttachShader(program.name(), vertexShader->name());
        glAttachShader(program.name(), fragmentShader->name());
        glLinkProgram(program.name());

        GLint linked = GL_FALSE;
        glGetProgramiv(program.name(), GL_LINK_STATUS, &linked);
        if (linked != GL_TRUE)
        {
            Nui::WebApi::Console::error(std::string{"a program of the tube does not link"});
            return std::nullopt;
        }

        auto const block = glGetUniformBlockIndex(program.name(), "Scene");
        if (block != GL_INVALID_INDEX)
            glUniformBlockBinding(program.name(), block, 0u);
        return program;
    }
}
