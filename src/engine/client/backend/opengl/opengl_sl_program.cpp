#include "opengl_sl_program.h"

#include "opengl_sl.h"

#include <base/detect.h>
#include <base/log.h>
#include <base/system.h>

#include <string>

#if defined(BACKEND_AS_OPENGL_ES) || !defined(CONF_BACKEND_OPENGL_ES)

#ifndef BACKEND_AS_OPENGL_ES
#include <GL/glew.h>
#else
#if defined(CONF_PLATFORM_IOS)
#include <OpenGLES/ES3/gl.h>
#include <OpenGLES/ES3/glext.h>
#else
#include <GLES3/gl3.h>
#endif
#endif

void CGLSLProgram::CreateProgram()
{
	m_ProgramId = glCreateProgram();
	if(m_ProgramId == 0)
		log_error("gfx/opengl/shader", "Failed to create a shader program.");
}

void CGLSLProgram::DeleteProgram()
{
	if(m_ProgramId == 0)
		return;
	m_IsLinked = false;
	glDeleteProgram(m_ProgramId);
	m_ProgramId = 0;
}

bool CGLSLProgram::AddShader(CGLSL *pShader) const
{
	if(m_ProgramId != 0 && pShader->IsLoaded())
	{
		glAttachShader(m_ProgramId, pShader->GetShaderId());
		return true;
	}
	return false;
}

void CGLSLProgram::DetachShader(CGLSL *pShader) const
{
	if(pShader->IsLoaded())
	{
		DetachShaderById(pShader->GetShaderId());
	}
}

void CGLSLProgram::DetachShaderById(TWGLuint ShaderId) const
{
	glDetachShader(m_ProgramId, ShaderId);
}

bool CGLSLProgram::LinkProgram()
{
	if(m_ProgramId == 0)
		return false;

	glLinkProgram(m_ProgramId);
	TWGLint LinkStatus = GL_FALSE;
	glGetProgramiv(m_ProgramId, GL_LINK_STATUS, &LinkStatus);
	m_IsLinked = LinkStatus == GL_TRUE;
	if(!m_IsLinked)
	{
		TWGLint LogLength = 0;
		glGetProgramiv(m_ProgramId, GL_INFO_LOG_LENGTH, &LogLength);
		if(LogLength > 0)
		{
			std::string Log(LogLength, '\0');
			glGetProgramInfoLog(m_ProgramId, Log.size(), nullptr, &Log.front());
			if(Log.size() >= 2 && Log[Log.size() - 2] == '\n')
			{
				Log[Log.size() - 2] = '\0';
			}
			log_error("gfx/opengl/shader", "Failed to link shader program '%d'. The linker returned:\n%s", m_ProgramId, Log.c_str());
		}
		else
		{
			log_error("gfx/opengl/shader", "Failed to link shader program '%d'. The linker did not return an error.", m_ProgramId);
		}
	}

	DetachAllShaders();
	return m_IsLinked;
}

void CGLSLProgram::DetachAllShaders() const
{
	TWGLuint aShaders[100];
	GLsizei ReturnedCount = 0;
	while(true)
	{
		glGetAttachedShaders(m_ProgramId, std::size(aShaders), &ReturnedCount, aShaders);

		if(ReturnedCount > 0)
		{
			for(GLsizei i = 0; i < ReturnedCount; ++i)
			{
				DetachShaderById(aShaders[i]);
			}
		}

		if(ReturnedCount < (GLsizei)std::size(aShaders))
		{
			break;
		}
	}
}

void CGLSLProgram::SetUniformVec4(int Loc, int Count, const float *pValues)
{
	glUniform4fv(Loc, Count, pValues);
}

void CGLSLProgram::SetUniformVec3(int Loc, int Count, const float *pValues)
{
	glUniform3fv(Loc, Count, pValues);
}

void CGLSLProgram::SetUniformMat4(int Loc, int Count, const float *pValues)
{
	glUniformMatrix4fv(Loc, Count, GL_FALSE, pValues);
}

void CGLSLProgram::SetUniformVec2(int Loc, int Count, const float *pValues)
{
	glUniform2fv(Loc, Count, pValues);
}

void CGLSLProgram::SetUniform(int Loc, int Count, const float *pValues)
{
	glUniform1fv(Loc, Count, pValues);
}

void CGLSLProgram::SetUniform(int Loc, const int Value)
{
	glUniform1i(Loc, Value);
}

void CGLSLProgram::SetUniform(int Loc, const float Value)
{
	glUniform1f(Loc, Value);
}

void CGLSLProgram::SetUniform(int Loc, const bool Value)
{
	glUniform1i(Loc, (int)Value);
}

int CGLSLProgram::GetUniformLoc(const char *pName) const
{
	return m_IsLinked ? glGetUniformLocation(m_ProgramId, pName) : -1;
}

void CGLSLProgram::UseProgram() const
{
	if(m_IsLinked)
		glUseProgram(m_ProgramId);
}

TWGLuint CGLSLProgram::GetProgramId() const
{
	return m_ProgramId;
}

CGLSLProgram::CGLSLProgram()
{
	m_ProgramId = 0;
	m_IsLinked = false;
}

CGLSLProgram::~CGLSLProgram()
{
	DeleteProgram();
}

#endif
