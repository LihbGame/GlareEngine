#include "ShaderCompiler.h"
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <stdexcept>
#include "Engine/FileUtility.h"
#include "Engine/EngineLog.h"
#include <../packages/dxc_2023_08_14/inc/dxcapi.h>

inline std::wstring string2wstring(const char* str)
{
	std::string strcopy(str);
	return std::wstring(strcopy.begin(), strcopy.end());
}

ShaderCompiler::ShaderCompiler(bool useDxc)
	: m_UseDxc(useDxc)
{
	Microsoft::WRL::ComPtr<IDxcUtils> utils;
	if (FAILED(DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&utils))) ||
		FAILED(DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&m_DxcCompiler))))
		throw std::runtime_error("DXC initialization failed");
	m_DxcUtils = utils.Detach();
}

ShaderCompiler& ShaderCompiler::Get()
{
	static std::unique_ptr<ShaderCompiler> s_ShaderCompiler;
	if (!s_ShaderCompiler)
	{
		s_ShaderCompiler = std::make_unique<ShaderCompiler>(true);
	}
	return *s_ShaderCompiler;
}

ShaderCompiler::~ShaderCompiler()
{
	m_DxcUtils->Release();
	m_DxcCompiler->Release();
}

ShaderBinary ShaderCompiler::Compile(const char* shaderFilePath, const char* entryPoint, const char* profile, const ShaderDefinitions& definitions)
{
	assert(shaderFilePath && entryPoint && profile);

	auto sourceCode = FileUtility::ReadFile(shaderFilePath, EFileMode::Text);
	if (!sourceCode || sourceCode->empty())
		return {};
	const auto sourceCodeSize = sourceCode->size();

	if (m_UseDxc)
	{
		using Microsoft::WRL::ComPtr;
		using ShaderDefine = std::pair<std::wstring, std::wstring>;
		std::vector<ShaderDefine> shaderDefines(definitions.GetDefinitions().size());
		std::vector<DxcDefine> dxcDefines(definitions.GetDefinitions().size());

		uint32_t Index = 0u;
		for(const auto& nameValue : definitions.GetDefinitions())
		{
			shaderDefines[Index].first = std::wstring(nameValue.first.begin(), nameValue.first.end());
			shaderDefines[Index].second = std::wstring(nameValue.second.begin(), nameValue.second.end());

			dxcDefines[Index].Name = shaderDefines[Index].first.c_str();
			dxcDefines[Index].Value = shaderDefines[Index].second.c_str();

			++Index;
		}

		std::vector<const wchar_t*> args
		{
#if defined(DEBUG) || defined(_DEBUG)
			L"-Zi",
			L"-Od",
			L"-Qembed_debug",
			L"-HV", L"2016"
#else
			L"-Qstrip_debug",
			L"-Qstrip_reflect"
#endif
		};

		ComPtr<IDxcCompilerArgs> compileArgs;
		if (FAILED(m_DxcUtils->BuildArguments(
			string2wstring(shaderFilePath).c_str(),
			string2wstring(entryPoint).c_str(),
			string2wstring(profile).c_str(),
			args.data(),
			static_cast<uint32_t>(args.size()),
			dxcDefines.data(),
			static_cast<uint32_t>(dxcDefines.size()),
			&compileArgs)))
			return {};

		DxcBuffer dxcBuffer{ sourceCode->data(), sourceCodeSize, DXC_CP_ACP };
		ComPtr<IDxcIncludeHandler> includeHandler;
		ComPtr<IDxcResult> result;
		HRESULT status = E_FAIL;
		if (FAILED(m_DxcUtils->CreateDefaultIncludeHandler(&includeHandler)) ||
			FAILED(m_DxcCompiler->Compile(&dxcBuffer, compileArgs->GetArguments(), compileArgs->GetCount(),
				includeHandler.Get(), IID_PPV_ARGS(&result))) || FAILED(result->GetStatus(&status)))
			return {};

		if (FAILED(status))
		{
			ComPtr<IDxcBlobEncoding> error;
			if (SUCCEEDED(result->GetErrorBuffer(&error)) && error)
				EngineLog::AddLog(L"ShaderCompiler: Failed to compile %hs\n%hs", shaderFilePath,
					static_cast<const char*>(error->GetBufferPointer()));
			return {};
		}
		ComPtr<IDxcBlob> blob;
		if (FAILED(result->GetResult(&blob)) || !blob)
			return {};
		return ShaderBinary(blob->GetBufferPointer(), blob->GetBufferSize());
	}
	else
	{
		ID3DBlob* blob = nullptr;
		ID3DBlob* error = nullptr;

		// https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/d3dcompile-constants
		// https://learn.microsoft.com/en-us/windows/win32/direct3dhlsl/d3dcompile-effect-constants
#if defined(DEBUG) || defined(_DEBUG)
		uint32_t Flags = D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY | D3DCOMPILE_DEBUG;
#else
		uint32_t Flags = D3DCOMPILE_ENABLE_BACKWARDS_COMPATIBILITY; /// Forces strict compile, which might not allow for legacy syntax.
#endif

		uint32_t index = 0u;
		std::vector<D3D_SHADER_MACRO> d3dMacros(definitions.GetDefinitions().size());
		for(const auto& NameValue : definitions.GetDefinitions())
		{
			d3dMacros[index].Name = NameValue.first.c_str();
			d3dMacros[index].Definition = NameValue.second.c_str();
			++index;
		}

		if (FAILED(::D3DCompile2(
			sourceCode->data(),
			sourceCodeSize,
			shaderFilePath,
			d3dMacros.data(),
			D3D_COMPILE_STANDARD_FILE_INCLUDE,
			entryPoint,
			profile,
			Flags,
			0u,
			0u,
			nullptr,
			0u,
			&blob,
			&error)))
		{
			auto shaderFile = string2wstring(shaderFilePath);
			auto errorMsg = string2wstring(static_cast<const char*>(error->GetBufferPointer()));
			EngineLog::AddLog(L"ShaderCompiler: Faild to compile shader: \"%s\"\n%s", shaderFile.c_str(), errorMsg.c_str());
			error->Release();

			return ShaderBinary();
		}
		else
		{
			ShaderBinary binary(blob->GetBufferPointer(), blob->GetBufferSize());
			blob->Release();
			return binary;
		}
	}
}
