#pragma once

#include <GLES3/gl3.h>

#include <optional>
#include <string>
#include <utility>

namespace NuiSftpPage::Tube
{
    /**
     * @brief Owns one object of OpenGL.
     *
     * @tparam Release Deletes the object. The context it was made in has to be the current one.
     */
    template <auto Release>
    class Handle
    {
      public:
        Handle() = default;
        explicit Handle(GLuint name)
            : name_{name}
        {}
        ~Handle()
        {
            if (name_ != 0u)
                Release(name_);
        }
        Handle(Handle const&) = delete;
        Handle& operator=(Handle const&) = delete;
        Handle(Handle&& other) noexcept
            : name_{std::exchange(other.name_, 0u)}
        {}
        Handle& operator=(Handle&& other) noexcept
        {
            std::swap(name_, other.name_);
            return *this;
        }

        GLuint name() const
        {
            return name_;
        }

      private:
        GLuint name_ = 0u;
    };

    namespace Release
    {
        inline void buffer(GLuint name)
        {
            glDeleteBuffers(1, &name);
        }
        inline void vertexArray(GLuint name)
        {
            glDeleteVertexArrays(1, &name);
        }
        inline void texture(GLuint name)
        {
            glDeleteTextures(1, &name);
        }
        inline void shader(GLuint name)
        {
            glDeleteShader(name);
        }
        inline void program(GLuint name)
        {
            glDeleteProgram(name);
        }
    }

    using Buffer = Handle<Release::buffer>;
    using VertexArray = Handle<Release::vertexArray>;
    using Texture = Handle<Release::texture>;
    using Shader = Handle<Release::shader>;
    using Program = Handle<Release::program>;

    Buffer makeBuffer();
    VertexArray makeVertexArray();
    Texture makeTexture();

    /**
     * @brief Compiles and links a program. Its block "Scene" is bound to point 0.
     *
     * @return Empty when the driver refuses a shader, the reason is in the console then.
     */
    std::optional<Program> makeProgram(std::string const& vertexSource, std::string const& fragmentSource);
}
