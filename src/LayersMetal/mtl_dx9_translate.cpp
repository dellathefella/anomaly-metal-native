// mtl_dx9_translate.cpp — DX9-era XRay HLSL -> SM6 source rewriting.
// Textual, line-oriented: the corpus is machine-generated-clean (one
// declaration per line, guarded includes), which keeps the translator small.

#include "mtl_dx9_translate.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>

namespace fs = std::filesystem;

namespace xray::metal
{

	namespace
	{

		std::string ReadFile(const std::string& p)
		{
			std::ifstream f(p, std::ios::binary);
			if (!f)
				return {};
			std::ostringstream ss;
			ss << f.rdbuf();
			return ss.str();
		}

		std::string DirOf(const std::string& p)
		{
			const auto pos = p.find_last_of("/\\");
			return pos == std::string::npos ? std::string(".") : p.substr(0, pos);
		}

		std::string NormSlashes(std::string s)
		{
			for (auto& c : s)
				if (c == '\\')
					c = '/';
			return s;
		}

		struct Ctx
		{
			std::vector<std::string> includeDirs;
			std::vector<std::string> stack; // include cycle guard
			std::vector<std::string>* notes = nullptr;
			bool ok = true;
			std::string firstError;
			void Fail(const std::string& msg)
			{
				if (ok)
				{
					ok = false;
					firstError = msg;
				}
			}
		};

		std::string ExpandIncludes(const std::string& src, const std::string& path, Ctx& ctx, int depth)
		{
			if (depth > 24)
			{
				ctx.Fail("include depth exceeded at " + path);
				return {};
			}
			ctx.stack.push_back(path);

			static const std::regex incRe(R"(^\s*#\s*include\s*([\"<])([^\">]+)[\">])");
			std::istringstream in(src);
			std::string line, out;
			int lineNo = 0;
			const std::string dir = DirOf(path);

			while (std::getline(in, line))
			{
				lineNo++;
				std::smatch m;
				if (std::regex_search(line, m, incRe))
				{
					const std::string name = NormSlashes(m[2].str());
					std::string found;
					std::vector<std::string> bases;
					bases.push_back(dir);
					for (const auto& d : ctx.includeDirs)
						bases.push_back(d);
					for (const auto& b : bases)
					{
						std::error_code ec;
						const fs::path cand = fs::path(b) / name;
						if (fs::exists(cand, ec))
						{
							found = cand.string();
							break;
						}
					}
					if (found.empty())
					{
						ctx.Fail("missing include '" + m[2].str() + "' (" + path + ":" + std::to_string(lineNo) + ")");
						out += line;
						out += '\n';
						continue;
					}
					if (std::find(ctx.stack.begin(), ctx.stack.end(), found) != ctx.stack.end())
					{
						// Re-entrant include; #ifndef guards make elision safe.
						ctx.notes->push_back("elided cyclic include " + found);
						out += "\n#line " + std::to_string(lineNo + 1) + " \"" + path + "\"\n";
						continue;
					}
					const std::string inc = ReadFile(found);
					if (inc.empty())
					{
						ctx.Fail("unreadable include " + found);
						out += line;
						out += '\n';
						continue;
					}
					const std::string exp = ExpandIncludes(inc, found, ctx, depth + 1);
					if (!ctx.ok)
						return {};
					out += "\n#line 1 \"" + NormSlashes(found) + "\"\n";
					out += exp;
					out += "\n#line " + std::to_string(lineNo + 1) + " \"" + NormSlashes(path) + "\"\n";
					continue;
				}
				out += line;
				out += '\n';
			}
			ctx.stack.pop_back();
			return out;
		}

		// sampler2D/samplerCUBE NAME [: register(sN)] ; -> Texture on unique tN.
		std::string RewriteSamplers(const std::string& src, Ctx& ctx)
		{
			static const std::regex declRe(
				R"(^(\s*)(?:uniform\s+)?(sampler2D|sampler3D|sampler1D|samplerCUBE|sampler)(?![0-9A-Za-z_])\s+([A-Za-z_][A-Za-z0-9_]*)\s*(?::\s*register\s*\(\s*(?:[pP][sS]\s*,\s*|[vV][sS]\s*,\s*)?[sS]\s*(\d+)\s*\))?\s*(=\s*sampler_state\s*\{[^}]*\}\s*)?;\s*$)");
			static const std::regex anySamplerRe(R"((^|[^\w])sampler(2D|3D|1D|CUBE)?(?![0-9A-Za-z_]))");
			std::istringstream in(src);
			std::string line, out;
			std::set<int> usedT;
			int nextT = 0;
			int lineNo = 0;

			while (std::getline(in, line))
			{
				lineNo++;
				// Declarations may carry a trailing // comment; match against
				// the code portion and re-append the comment afterwards.
				std::string code = line, comment;
				const auto cpos = code.find("//");
				if (cpos != std::string::npos)
				{
					comment = code.substr(cpos);
					code.erase(cpos);
				}
				// Preprocessor directives (#define SMAATexture2D(tex) sampler2D tex,
				// etc.) are not sampler declarations — leave them for DXC.
				{
					const auto first = code.find_first_not_of(" \t");
					if (first != std::string::npos && code[first] == '#')
					{
						out += line;
						out += '\n';
						continue;
					}
				}
				std::smatch m;
				if (std::regex_match(code, m, declRe))
				{
					const std::string kind = m[2].str();
					const char* texType = kind == "sampler3D"      ? "Texture3D<float4> "
					                      : kind == "sampler1D"    ? "Texture1D<float4> "
					                      : kind == "samplerCUBE"  ? "TextureCube<float4> "
					                                             : "Texture2D<float4> "; // sampler2D + DX7 'sampler'
					const std::string name = m[3];
					// libc++ std::regex can report the outer optional group as
					// matched with the nested digit capture unset — guard it.
					int t = nextT;
					if (m[4].matched && m[5].matched && !m[5].str().empty())
					{
						try
						{
							t = std::stoi(m[5].str());
						}
						catch (const std::exception&)
						{
							ctx.Fail("bad register() index on sampler '" + name + "'");
							return out;
						}
					}
					while (usedT.count(t))
						t++;
					usedT.insert(t);
					if (!m[4].matched && t >= nextT)
						nextT = t + 1;
					code = m[1].str() + texType + name + " : register(t" + std::to_string(t) + ");";
					// Per-stage sampler object: sampler slot mirrors the
					// texture slot (= DX9 stage when register(sN) is given),
					// so recorded TSS filter/address states bind 1:1.
					code += "\n" + m[1].str() + "SamplerState " + name + "_smplr : register(s" + std::to_string(t) + ");";
					if (m[6].matched)
						ctx.notes->push_back("sampler_state init on '" + name + "' dropped (default sampler used)");
					line = code + comment;
				}
				else if (std::regex_search(code, anySamplerRe))
					ctx.Fail("unhandled sampler declaration (line " + std::to_string(lineNo) + "): " + code);
				out += line;
				out += '\n';
			}
			return out;
		}

		// DX9 c-register bindings on globals: binding layout is the backend's
		// problem (constant buffer packing), and DXC rejects the syntax.
		void StripCRegisters(std::string& body, Ctx& ctx)
		{
			static const std::regex cReg(R"(\s*:\s*register\s*\(\s*[cC]\s*\d+\s*\))");
			std::string out;
			std::string rest = body;
			for (;;)
			{
				std::smatch m;
				if (!std::regex_search(rest, m, cReg))
				{
					out += rest;
					break;
				}
				out.append(rest, 0, m.position());
				rest.erase(0, m.position() + m.length());
				ctx.notes->push_back("stripped DX9 c-register binding");
			}
			body.swap(out);
		}

		// Identifier-aware token call rewrite: "tex2D (" -> "_tex2D(" but never
		// inside another identifier. DX9 corpus style pads the call name, so
		// whitespace before '(' is allowed; the '(' is the right boundary.
		void ReplaceToken(std::string& s, const std::string& from, const std::string& to)
		{
			size_t pos = 0;
			while ((pos = s.find(from, pos)) != std::string::npos)
			{
				const bool boundaryOk = pos == 0 || !(std::isalnum(static_cast<unsigned char>(s[pos - 1])) || s[pos - 1] == '_');
				size_t p = pos + from.size();
				while (p < s.size() && (s[p] == ' ' || s[p] == '\t'))
					p++;
				if (boundaryOk && p < s.size() && s[p] == '(')
				{
					s.replace(pos, p - pos, to);
					pos += to.size();
				}
				else
					pos += from.size();
			}
		}

		// Identifier-aware word rewrite with both-side boundaries (no paren
		// requirement): used for DXC-reserved identifiers used by the corpus.
		void ReplaceWord(std::string& s, const std::string& from, const std::string& to)
		{
			size_t pos = 0;
			while ((pos = s.find(from, pos)) != std::string::npos)
			{
				const bool leftOk = pos == 0 ||
				                    !(std::isalnum(static_cast<unsigned char>(s[pos - 1])) || s[pos - 1] == '_');
				const size_t after = pos + from.size();
				const bool rightOk = after >= s.size() ||
				                     !(std::isalnum(static_cast<unsigned char>(s[after])) || s[after] == '_');
				if (leftOk && rightOk)
				{
					s.replace(pos, from.size(), to);
					pos += to.size();
				}
				else
					pos = after;
			}
		}

		const char* kPrelude =
			"// xrRenderMetal DX9 compatibility prelude\n"
			"float4 _tex2D(Texture2D<float4> t, SamplerState s, float2 uv) { return t.Sample(s, uv); }\n"
			"float4 _tex2D(Texture2D<float4> t, SamplerState s, float2 uv, float bias) { return t.SampleBias(s, uv, bias); }\n"
			"float4 _tex2D(Texture2D<float4> t, SamplerState s, float2 uv, float2 ddx, float2 ddy) { return t.SampleGrad(s, uv, ddx, ddy); }\n"
			"float4 _tex2Dproj(Texture2D<float4> t, SamplerState s, float4 c) { return t.Sample(s, c.xy / c.w); }\n"
			"float4 _tex2Dlod(Texture2D<float4> t, SamplerState s, float4 c) { return t.SampleLevel(s, c.xy, c.w); }\n"
			"float4 _texCUBE(TextureCube<float4> t, SamplerState s, float3 d) { return t.Sample(s, d); }\n"
			"float4 _tex1D(Texture1D<float4> t, SamplerState s, float u) { return t.Sample(s, u); }\n"
			"float4 _tex3D(Texture3D<float4> t, SamplerState s, float3 uvw) { return t.Sample(s, uvw); }\n"
			"float4 _tex3Dlod(Texture3D<float4> t, SamplerState s, float4 c) { return t.SampleLevel(s, c.xyz, c.w); }\n";

	} // namespace

	Dx9Translation TranslateDx9Shader(const std::string& source, const std::string& sourcePath, ShaderStage stage,
	                                   const std::vector<std::string>& includeDirs, const Dx9TranslateOptions& opts)
	{
		Dx9Translation res;
		Ctx ctx;
		ctx.includeDirs = includeDirs;
		ctx.notes = &res.notes;

		std::string body = ExpandIncludes(source, sourcePath, ctx, 0);
		// Anomaly-only shaders extracted from the game archive (pda_overlay)
		// compile against the base tree's common.h, which lacks two helpers
		// from Anomaly's common_functions.h. Supply them after the shader's
		// first #include (noise() reads `timers`, so it must follow common.h).
		if (ctx.ok)
		{
			const auto uses = [&](const char* fn) { return std::regex_search(body, std::regex(std::string("\\b") + fn + "\\s*\\(")); };
			const auto defines = [&](const char* fn) { return std::regex_search(body, std::regex(std::string("\\bfloat\\s+") + fn + "\\s*\\(\\s*float")); };
			std::string compat;
			if (uses("rand") && !defines("rand"))
				compat += "float rand(float n) { return frac(cos(n) * 343.42); }\n";
			if (uses("noise") && !defines("noise"))
				compat += "float noise(float2 tc) { return frac(sin(dot(tc, float2(12.0, 78.0) + (timers.x))) * 43758.0) * 0.25f; }\n";
			const size_t inc = source.find("#include");
			const size_t eol = inc == std::string::npos ? std::string::npos : source.find('\n', inc);
			if (!compat.empty() && eol != std::string::npos)
			{
				std::string patched = source;
				patched.insert(eol + 1, compat);
				Ctx ctx2;
				ctx2.includeDirs = includeDirs;
				ctx2.notes = &res.notes;
				body = ExpandIncludes(patched, sourcePath, ctx2, 0);
				ctx = ctx2;
			}
		}
		if (!ctx.ok)
		{
			res.error = ctx.firstError;
			return res;
		}
		body = RewriteSamplers(body, ctx);
		if (!ctx.ok)
		{
			res.error = ctx.firstError;
			return res;
		}
		StripCRegisters(body, ctx);

		ReplaceToken(body, "tex2Dlod", "_tex2Dlod");
		ReplaceToken(body, "tex2Dproj", "_tex2Dproj");
		ReplaceToken(body, "tex2D", "_tex2D");
		ReplaceToken(body, "tex3Dlod", "_tex3Dlod");
		ReplaceToken(body, "tex3D", "_tex3D");
		ReplaceToken(body, "texCUBE", "_texCUBE");
		ReplaceToken(body, "tex1D", "_tex1D");

		// Per-stage sampler argument: _tex2D(NAME, ...) -> _tex2D(NAME,
		// NAME_smplr, ...). The first argument of every rewritten sample call
		// is the declared sampler identifier (RewriteSamplers emitted its
		// _smplr companion).
		{
			static const std::regex texCallRe(
				R"((_tex(?:2D|2Dlod|2Dproj|CUBE|3D|3Dlod|1D)\s*\(\s*)([A-Za-z_][A-Za-z0-9_]*)(\s*,))");
			body = std::regex_replace(body, texCallRe, "$1$2, $2_smplr$3");
		}

		// SM3 vertex inputs are always float: skin.h's 1-bone layout declares
		// `int4 N : NORMAL` over a D3DCOLOR, then indexes with N.w*255 (the
		// float 0..1 encoding; SM3 mova rounds). Under SM6 that is a true int
		// input, which Metal cannot even feed from a normalized format. Keep
		// it float and round the bone index like skinning_3 already does.
		body = std::regex_replace(body, std::regex(R"(\bint4(\s+N\s*:\s*NORMAL\s*;))"), "float4$1");
		body = std::regex_replace(body, std::regex(R"(v\.N\.w\s*\*\s*\(int\)255)"), "(v.N.w*255+0.3)");

		// DXC reserves 'point' (point-sampling operator); the corpus uses it
		// as a plain parameter name.
		ReplaceWord(body, "point", "xr_point");

		// DXC forbids non-scalar ternary conditions (fxc evaluated them
		// component-wise); rewrite `(vec CMP x) ? a : b` to select(), which is
		// component-wise. Only parenthesised comparison conditions match, so
		// ordinary scalar control-flow ternaries are left alone.
		body = std::regex_replace(body, std::regex(R"(\(([^()]*[<>=!][^()]*)\)\s*\?\s*([^?:;()]+?)\s*:\s*([^?:;()]+?)\s*(?=[;,)]))"),
		                          "select(($1), $2, $3)");

		// DX9 system semantics on PS outputs: COLOR<N> -> SV_TARGET<N>. When
		// COLOR* is used on PS *inputs* (reading a prior MRT pass) the caller
		// retries with colorInputsAsTexcoord. The DX9 fixed-function FOG
		// semantic becomes a plain user semantic (R7 computes fog itself).
		if (stage == ShaderStage::Pixel)
		{
			if (opts.colorInputsAsTexcoord)
			{
				// Classify structs by how this file uses them: as a function
				// PARAMETER type -> DX11 PS input (COLOR* illegal -> high
				// TEXCOORD slots), as a RETURN type -> output (SV_TARGET).
				// COLOR semantics outside struct blocks are function outputs.
				std::set<std::string> structs, inputS, outputS;
				static const std::regex structDef(R"(struct\s+([A-Za-z_]\w*))");
				{
					auto a = std::sregex_iterator(body.begin(), body.end(), structDef);
					for (const auto b = std::sregex_iterator(); a != b; ++a)
						structs.insert((*a)[1].str());
				}
				static const std::regex paramUse(R"([,(]\s*([A-Za-z_]\w*)\s+[A-Za-z_]\w*\s*(?:\[\s*\d+\s*\])?\s*[),])");
				{
					auto a = std::sregex_iterator(body.begin(), body.end(), paramUse);
					for (const auto b = std::sregex_iterator(); a != b; ++a)
						if (structs.count((*a)[1].str()))
							inputS.insert((*a)[1].str());
				}
				static const std::regex retUse(R"(^\s*([A-Za-z_]\w*)\s+[A-Za-z_]\w*\s*\()");
				{
					std::istringstream si(body);
					std::string l;
					while (std::getline(si, l))
					{
						std::smatch mm;
						if (std::regex_search(l, mm, retUse) && structs.count(mm[1].str()))
							outputS.insert(mm[1].str());
					}
				}
				const auto mapColors = [](std::string& s, bool asTexcoord)
				{
					if (asTexcoord)
					{
						s = std::regex_replace(s, std::regex(R"(:\s*COLOR0\b)"), ": TEXCOORD10");
						s = std::regex_replace(s, std::regex(R"(:\s*COLOR1\b)"), ": TEXCOORD11");
						s = std::regex_replace(s, std::regex(R"(:\s*COLOR2\b)"), ": TEXCOORD12");
						s = std::regex_replace(s, std::regex(R"(:\s*COLOR\b)"), ": TEXCOORD10");
					}
					else
						s = std::regex_replace(s, std::regex(R"(:\s*COLOR(\d*))"), ": SV_TARGET$1");
				};
				static const std::regex structHead(R"(struct\s+([A-Za-z_]\w*))");
				// COLOR semantics in entry-function parameter lists are PS inputs.
				const std::string stem = [&sourcePath]
				{
					auto slash = sourcePath.find_last_of("/\\");
					std::string base = slash == std::string::npos ? sourcePath : sourcePath.substr(slash + 1);
					auto dot = base.find_last_of('.');
					return dot == std::string::npos ? base : base.substr(0, dot);
				}();
				static const std::regex fnOpen(R"(([A-Za-z_][A-Za-z0-9_]*)\s*\()");
				std::vector<std::pair<size_t, size_t>> paramSpans; // [open, close]
				{
					auto a = std::sregex_iterator(body.begin(), body.end(), fnOpen);
					for (const auto b = std::sregex_iterator(); a != b; ++a)
					{
						const std::string nm = (*a)[1].str();
						if (!(nm.compare(0, 4, "main") == 0 || (!stem.empty() && nm.compare(0, stem.size(), stem) == 0)))
							continue;
						size_t open = static_cast<size_t>(a->position(0)) + nm.size();
						while (open < body.size() && body[open] != '(')
							open++;
						int depth = 0;
						size_t close = open;
						for (; close < body.size(); ++close)
						{
							if (body[close] == '(')
								depth++;
							else if (body[close] == ')')
							{
								depth--;
								if (!depth)
									break;
							}
						}
						if (close > open)
							paramSpans.emplace_back(open, close);
					}
				}
				for (auto it = paramSpans.rbegin(); it != paramSpans.rend(); ++it)
				{
					std::string span = body.substr(it->first, it->second - it->first + 1);
					mapColors(span, true);
					body.replace(it->first, it->second - it->first + 1, span);
				}
				std::string walked;
				size_t i = 0;
				for (;;)
				{
					std::smatch m;
					const std::string sub = body.substr(i);
					if (!std::regex_search(sub, m, structHead))
					{
						walked += sub;
						break;
					}
					const std::string name = m[1].str();
					const size_t absName = i + static_cast<size_t>(m.position(1));
					const size_t brace = body.find('{', absName);
					if (brace == std::string::npos)
					{
						walked += sub;
						break;
					}
					int depth = 0;
					size_t j = brace;
					for (; j < body.size(); ++j)
					{
						if (body[j] == '{')
							depth++;
						else if (body[j] == '}')
						{
							depth--;
							if (!depth)
								break;
						}
					}
					std::string blk = body.substr(brace, j - brace + 1);
					mapColors(blk, inputS.count(name) && !outputS.count(name));
					walked.append(body, i, brace - i);
					walked += blk;
					i = j + 1;
				}
				body.swap(walked);
				mapColors(body, false); // leftover COLOR semantics (function outputs)
			}
			else
				body = std::regex_replace(body, std::regex(R"(:\s*COLOR(\d*))"), ": SV_TARGET$1");
		}
		body = std::regex_replace(body, std::regex(R"(:\s*FOG\b)"), ": xrFog");

		if (stage == ShaderStage::Vertex)
		{
			// DXC assigns stage-I/O locations sequentially by declaration
			// order: a POSITION member in the VS output struct consumes
			// locn0 and shifts every later output relative to the PS input
			// struct (which never declares POSITION) — PSO linking then
			// fails with "Fragment input(s) ... mismatching vertex shader
			// output". The DX9 pre-transformed output position is the
			// SV_Position builtin: rewrite POSITION semantics inside the
			// entry function's return struct. Shared in/out structs are
			// left alone (both sides shift consistently).
			static const std::regex entryRe(R"((^|\n)\s*([A-Za-z_][A-Za-z0-9_]*)\s+main[A-Za-z0-9_]*\s*\()");
			static const std::set<std::string> rawTypes{ "float",  "float2", "float3", "float4",
				                                           "half",   "half2",  "half3",  "half4",
				                                           "vector", "void",   "bool",   "bool4" };
			std::set<std::string> retTypes, paramTypes;
			{
				auto a = std::sregex_iterator(body.begin(), body.end(), entryRe);
				for (const auto b = std::sregex_iterator(); a != b; ++a)
				{
					const std::string ret = (*a)[2].str();
					if (!rawTypes.count(ret))
						retTypes.insert(ret);
					const size_t open = a->position(0) + a->str().size() - 1; // '('
					int depth = 0;
					size_t close = open;
					for (; close < body.size(); ++close)
					{
						if (body[close] == '(')
							depth++;
						else if (body[close] == ')' && !--depth)
							break;
					}
					static const std::regex paramRe(R"(([A-Za-z_][A-Za-z0-9_]*)\s+[A-Za-z_][A-Za-z0-9_]*\s*(?=[,)]))");
					const std::string params = body.substr(open + 1, close - open - 1);
					auto pa = std::sregex_iterator(params.begin(), params.end(), paramRe);
					for (const auto pb = std::sregex_iterator(); pa != pb; ++pa)
						paramTypes.insert((*pa)[1].str());
				}
			}
			for (const std::string& t : retTypes)
			{
				if (paramTypes.count(t))
					continue; // shared in/out struct — leave as-is
				size_t sp = 0;
				while ((sp = body.find("struct", sp)) != std::string::npos)
				{
					size_t ns = sp + 6;
					while (ns < body.size() && (body[ns] == ' ' || body[ns] == '\t' || body[ns] == '\n' ||
					                            body[ns] == '\r'))
						ns++;
					size_t ne = ns;
					while (ne < body.size() && (std::isalnum(static_cast<unsigned char>(body[ne])) ||
					                            body[ne] == '_'))
						ne++;
					if (ne == ns || body.compare(ns, ne - ns, t) != 0)
					{
						sp = ne > sp + 6 ? ne : sp + 6;
						continue;
					}
					const size_t brace = body.find('{', ne);
					if (brace == std::string::npos)
						break;
					int depth = 0;
					size_t end = brace;
					for (; end < body.size(); ++end)
					{
						if (body[end] == '{')
							depth++;
						else if (body[end] == '}' && !--depth)
							break;
					}
					std::string blk = body.substr(brace, end - brace + 1);
					blk = std::regex_replace(blk, std::regex(R"(:\s*POSITION\b)"), ": SV_POSITION");
					body.replace(brace, end - brace + 1, blk);
					sp = end + 1;
				}
			}
		}

		if (stage == ShaderStage::Vertex)
		{
			// Entry functions that return the position directly:
			//   float4 main(float4 P : POSITION) : POSITION
			// (accum_mask.vs). The return semantic is the clip-space position
			// too; left as POSITION, DXC emitted an ordinary varying and
			// gl_Position stayed zero, so light-volume stencil masks never
			// rasterised and no spot/point light passed its stencil test.
			static const std::regex retPosRe(R"((\bmain[A-Za-z0-9_]*\s*\([^)]*\)\s*):\s*POSITION\b)");
			body = std::regex_replace(body, retPosRe, "$1: SV_POSITION");
		}

		std::ostringstream out;
		out << kPrelude << "\n#line 1 \"" << NormSlashes(sourcePath) << "\"\n" << body;
		res.hlsl = out.str();
		res.ok = true;
		return res;
	}

} // namespace xray::metal
