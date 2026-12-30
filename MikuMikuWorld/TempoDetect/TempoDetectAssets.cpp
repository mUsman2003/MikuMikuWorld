// Copyright (C) 2026 Kyle Chang (ported from next-sekai-editor-experiments)
// Licensed under the GNU AGPL-3.0-or-later; see Licenses/NextSekaiTempoDetect-AGPL-3.0-or-later.txt.
#include "TempoDetectAssets.h"
#include "../Application.h"

#include <brotli/decode.h>
#include <json.hpp>

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <Windows.h>
#include <winhttp.h>
#endif

namespace MikuMikuWorld::TempoDetect
{
	namespace
	{
		constexpr const char* CONFIG_URL =
			"https://raw.githubusercontent.com/qwewqa/next-sekai-editor-experiments/main/public/tempo-detect/config.json";
		constexpr const char* BUNDLE_URL =
			"https://raw.githubusercontent.com/qwewqa/next-sekai-editor-experiments/main/public/tempo-detect/staged-17-f16.rten.onnx.bundle.br";

		constexpr const char* CONFIG_FILENAME = "config.json";
		constexpr const char* BUNDLE_FILENAME = "staged-17-f16.rten.onnx.bundle.br";

		constexpr size_t BUNDLE_BYTES = 22746857u;
		constexpr size_t TOTAL_GRAPH_BYTES = 29741945u;
		constexpr const char* CONFIG_SHA256 = "afbfc17dd6661e9241ea2c6810b33324c006941c63d601f896ca2821197fce31";
		constexpr const char* BUNDLE_SHA256 = "e7cffe4bf4d962e7097a3ca4430d651a8d4b02d7d5e6a0e7d057980835905a66";
		constexpr const char* TOTAL_GRAPH_SHA256 = "b0d76b0ba85449e309084f0dabd496929c5733686a6c63082f6a542c977c3dfd";

		struct PinnedHash { const char* name; const char* sha256; };
		constexpr PinnedHash GRAPH_SHA256[] = {
			{ "down", "7c76d9bb220b570ee2454b54cbd68fd03f1779a3122cd3188066eb5e088dba0f" },
			{ "enc",  "0961d5116c90904453078b3e2d2143cada71223bf5677f55ca39f063a6fc2808" },
			{ "l0",   "33d05ea5ef76b618a2aea95f98aa1c01bae6825fad89e10ddcc8974d6eed2528" },
			{ "l1",   "b8f0ae36d8092a105b34cf7b9d880537b9b6babab0a7cb1dbd761d935a1bd445" },
			{ "l2",   "925e0b158a304dfee350218f9c4817f0fffbe4fe3e74032a6ad5dc8d29ed0857" },
			{ "l3",   "6783bfb1ce8258c59c2779dae16bb2271ef5643ac9f19f5085eb4d13d36101e5" },
			{ "l4",   "fbc8e3fa9b0b7bd60f5266e1bf7096b7c620e30c84f8a4601c320c96208584bc" },
			{ "l5",   "fa09347af4a1e2fee731af57d675dbf8444cb6a538eaa812708dbdff31e0f1df" },
			{ "l6",   "59dd83713801e86a215fd3bf6f9361e48ff8f0f392c2d5a6b97d0d0b758313db" },
			{ "l7",   "3d037f005904b6a5fcc6a1e28db6dfb571d953bf68dfcc2ffd17c3b8da4ab5c0" },
			{ "t0",   "92c4139a1a2cc0204337179786b4cc4fd6b5bf16c130161597b16e1b72aed116" },
			{ "t1",   "1007dd0934c0bf47e2f6051f7cf50b77e61af93146c9c24ec85703a1fecc7579" },
			{ "t2",   "362beddab988b68916c0cafdfba6bf9494a6c0be3955e14fb71793272ccf2931" },
			{ "t3",   "1300ff8ef677859f1b3ced3405ba3af423bb1d6e38b8ab8228bdb8139bf6e647" },
			{ "t4",   "93d25227b203dd2514032a3620695271fbcb82a9bd82423cce0aea3277376e70" },
			{ "t5",   "948b45a70054feea4ca1c3a37c3b532f05b9498097f8519b389269077854d35f" },
			{ "up",   "2e19e482ab2950a511c19b5c198d963eaf5cd046967533431576ae6350ca954d" },
		};

		const char* findPinnedGraphHash(const std::string& name)
		{
			for (const auto& entry : GRAPH_SHA256)
			{
				if (name == entry.name) return entry.sha256;
			}
			return nullptr;
		}

		// ---- Pure-C++ FIPS 180-4 SHA-256 ----
		inline uint32_t rotr32(uint32_t x, uint32_t n) { return (x >> n) | (x << (32u - n)); }

		constexpr uint32_t SHA256_K[64] = {
			0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u, 0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
			0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u, 0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
			0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu, 0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
			0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u, 0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
			0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u, 0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
			0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u, 0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
			0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u, 0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
			0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u, 0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u
		};

		struct Sha256Ctx
		{
			uint32_t state[8]{
				0x6a09e667u, 0xbb67ae85u, 0x3c6ef372u, 0xa54ff53au,
				0x510e527fu, 0x9b05688cu, 0x1f83d9abu, 0x5be0cd19u
			};
			uint64_t bitLen{ 0 };
			uint8_t buf[64]{};
			size_t bufLen{ 0 };

			void transform(const uint8_t block[64])
			{
				uint32_t w[64];
				for (int i = 0; i < 16; ++i)
				{
					w[i] = (uint32_t(block[i * 4]) << 24) |
						   (uint32_t(block[i * 4 + 1]) << 16) |
						   (uint32_t(block[i * 4 + 2]) << 8) |
						   uint32_t(block[i * 4 + 3]);
				}
				for (int i = 16; i < 64; ++i)
				{
					const uint32_t s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
					const uint32_t s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
					w[i] = w[i - 16] + s0 + w[i - 7] + s1;
				}
				uint32_t a = state[0], b = state[1], c = state[2], d = state[3];
				uint32_t e = state[4], f = state[5], g = state[6], h = state[7];
				for (int i = 0; i < 64; ++i)
				{
					const uint32_t S1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
					const uint32_t ch = (e & f) ^ ((~e) & g);
					const uint32_t temp1 = h + S1 + ch + SHA256_K[i] + w[i];
					const uint32_t S0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
					const uint32_t maj = (a & b) ^ (a & c) ^ (b & c);
					const uint32_t temp2 = S0 + maj;
					h = g; g = f; f = e; e = d + temp1;
					d = c; c = b; b = a; a = temp1 + temp2;
				}
				state[0] += a; state[1] += b; state[2] += c; state[3] += d;
				state[4] += e; state[5] += f; state[6] += g; state[7] += h;
			}

			void update(const uint8_t* data, size_t len)
			{
				bitLen += uint64_t(len) * 8u;
				while (len > 0)
				{
					const size_t take = std::min<size_t>(len, 64u - bufLen);
					std::memcpy(buf + bufLen, data, take);
					bufLen += take;
					data += take;
					len -= take;
					if (bufLen == 64u)
					{
						transform(buf);
						bufLen = 0;
					}
				}
			}

			std::string finalizeHex()
			{
				buf[bufLen++] = 0x80u;
				if (bufLen > 56u)
				{
					while (bufLen < 64u) buf[bufLen++] = 0;
					transform(buf);
					bufLen = 0;
				}
				while (bufLen < 56u) buf[bufLen++] = 0;
				for (int i = 7; i >= 0; --i)
					buf[bufLen++] = static_cast<uint8_t>((bitLen >> (i * 8)) & 0xffu);
				transform(buf);

				static constexpr char HEX[] = "0123456789abcdef";
				std::string out(64, '0');
				for (int i = 0; i < 8; ++i)
				{
					for (int b = 0; b < 4; ++b)
					{
						const uint8_t v = static_cast<uint8_t>((state[i] >> ((3 - b) * 8)) & 0xffu);
						out[i * 8 + b * 2] = HEX[v >> 4];
						out[i * 8 + b * 2 + 1] = HEX[v & 0x0fu];
					}
				}
				return out;
			}
		};

		// ---- Filesystem cache helpers ----
		namespace fs = std::filesystem;

		std::vector<fs::path> getCacheDirs()
		{
			std::vector<fs::path> dirs;
			dirs.push_back(fs::u8path(Application::getAppDir()) / "res" / "tempo-detect");
#ifdef _WIN32
			wchar_t buf[MAX_PATH * 2]{};
			DWORD len = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, static_cast<DWORD>(std::size(buf)));
			if (len > 0 && len < std::size(buf))
				dirs.push_back(fs::path(buf) / L"MikuMikuWorld" / L"tempo-detect");
#endif
			return dirs;
		}

		bool readFileBytes(const fs::path& path, std::vector<uint8_t>& out)
		{
			std::error_code ec;
			if (!fs::is_regular_file(path, ec))
				return false;
			std::ifstream ifs(path, std::ios::binary | std::ios::ate);
			if (!ifs)
				return false;
			const std::streamsize sz = ifs.tellg();
			if (sz <= 0 || sz > 128 * 1024 * 1024)
				return false;
			ifs.seekg(0, std::ios::beg);
			out.resize(static_cast<size_t>(sz));
			return static_cast<bool>(ifs.read(reinterpret_cast<char*>(out.data()), sz));
		}

		bool writeFileAtomic(const fs::path& path, const std::vector<uint8_t>& data)
		{
			std::error_code ec;
			fs::create_directories(path.parent_path(), ec);
			fs::path tmp = path;
			tmp += L".tmp";
			{
				std::ofstream ofs(tmp, std::ios::binary | std::ios::trunc);
				if (!ofs)
					return false;
				ofs.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(data.size()));
				ofs.flush();
				if (!ofs)
				{
					ofs.close();
					fs::remove(tmp, ec);
					return false;
				}
			}
			fs::rename(tmp, path, ec);
			if (ec)
			{
				fs::remove(path, ec);
				ec.clear();
				fs::rename(tmp, path, ec);
			}
			if (ec)
			{
				fs::remove(tmp, ec);
				return false;
			}
			return true;
		}

		void saveToFirstWritableCache(const char* filename, const std::vector<uint8_t>& data)
		{
			for (const auto& dir : getCacheDirs())
			{
				if (writeFileAtomic(dir / filename, data))
					return;
			}
		}

		bool tryLoadVerifiedFromCache(const char* filename, const char* expectedSha, std::vector<uint8_t>& out, const char* altSha = nullptr)
		{
			for (const auto& dir : getCacheDirs())
			{
				std::vector<uint8_t> bytes;
				if (!readFileBytes(dir / filename, bytes))
					continue;
				const std::string h = sha256Hex(bytes.data(), bytes.size());
				if (h == expectedSha || (altSha && h == altSha))
				{
					out = std::move(bytes);
					return true;
				}
			}
			return false;
		}

		// ---- WinHTTP streaming download ----
#ifdef _WIN32
		std::wstring utf8ToWide(const std::string& s)
		{
			if (s.empty()) return {};
			int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
			if (len <= 0) return {};
			std::wstring w(static_cast<size_t>(len), L'\0');
			MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), w.data(), len);
			return w;
		}

		bool winHttpDownload(
			const std::string& url,
			size_t expectedBytes,
			std::vector<uint8_t>& out,
			const std::atomic<bool>& cancel,
			const ProgressFn& onProgress,
			const char* statusLabel,
			std::string& outError)
		{
			out.clear();
			const std::wstring wUrl = utf8ToWide(url);
			URL_COMPONENTS uc{};
			uc.dwStructSize = sizeof(uc);
			wchar_t host[256]{};
			wchar_t path[2048]{};
			uc.lpszHostName = host;
			uc.dwHostNameLength = static_cast<DWORD>(std::size(host));
			uc.lpszUrlPath = path;
			uc.dwUrlPathLength = static_cast<DWORD>(std::size(path));
			if (!WinHttpCrackUrl(wUrl.c_str(), static_cast<DWORD>(wUrl.size()), 0, &uc))
			{
				outError = "Invalid model download URL.";
				return false;
			}

			HINTERNET hSession = WinHttpOpen(
				L"MikuMikuWorldForAurora/5.1",
				WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
				WINHTTP_NO_PROXY_NAME,
				WINHTTP_NO_PROXY_BYPASS,
				0);
			if (!hSession)
			{
				hSession = WinHttpOpen(
					L"MikuMikuWorldForAurora/5.1",
					WINHTTP_ACCESS_TYPE_DEFAULT_PROXY,
					WINHTTP_NO_PROXY_NAME,
					WINHTTP_NO_PROXY_BYPASS,
					0);
			}
			if (!hSession)
			{
				outError = "Failed to initialize WinHTTP session.";
				return false;
			}

			DWORD protocols = WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_2;
#ifdef WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3
			protocols |= WINHTTP_FLAG_SECURE_PROTOCOL_TLS1_3;
#endif
			WinHttpSetOption(hSession, WINHTTP_OPTION_SECURE_PROTOCOLS, &protocols, sizeof(protocols));
			WinHttpSetTimeouts(hSession, 15000, 15000, 30000, 120000);

			HINTERNET hConnect = WinHttpConnect(hSession, host, uc.nPort, 0);
			if (!hConnect)
			{
				WinHttpCloseHandle(hSession);
				outError = "Failed to connect to GitHub to download tempo model.";
				return false;
			}

			DWORD reqFlags = (uc.nScheme == INTERNET_SCHEME_HTTPS) ? WINHTTP_FLAG_SECURE : 0;
			HINTERNET hRequest = WinHttpOpenRequest(hConnect, L"GET", path, nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, reqFlags);
			if (!hRequest)
			{
				WinHttpCloseHandle(hConnect);
				WinHttpCloseHandle(hSession);
				outError = "Failed to open HTTP request for tempo model.";
				return false;
			}

			DWORD redirPolicy = WINHTTP_OPTION_REDIRECT_POLICY_ALWAYS;
			WinHttpSetOption(hRequest, WINHTTP_OPTION_REDIRECT_POLICY, &redirPolicy, sizeof(redirPolicy));

			bool ok = WinHttpSendRequest(hRequest, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) != FALSE;
			if (ok) ok = WinHttpReceiveResponse(hRequest, nullptr) != FALSE;

			if (!ok)
			{
				const DWORD err = GetLastError();
				WinHttpCloseHandle(hRequest);
				WinHttpCloseHandle(hConnect);
				WinHttpCloseHandle(hSession);
				outError = "Failed to download tempo detection model (WinHTTP error " + std::to_string(err) + ").";
				return false;
			}

			DWORD statusCode = 0;
			DWORD statusSize = sizeof(statusCode);
			WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &statusCode, &statusSize, WINHTTP_NO_HEADER_INDEX);
			if (statusCode < 200 || statusCode >= 300)
			{
				WinHttpCloseHandle(hRequest);
				WinHttpCloseHandle(hConnect);
				WinHttpCloseHandle(hSession);
				outError = "Failed to download tempo detection model (HTTP " + std::to_string(statusCode) + ").";
				return false;
			}

			DWORD contentLen = 0;
			DWORD clSize = sizeof(contentLen);
			if (!WinHttpQueryHeaders(hRequest, WINHTTP_QUERY_CONTENT_LENGTH | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &contentLen, &clSize, WINHTTP_NO_HEADER_INDEX))
				contentLen = 0;
			const size_t total = (contentLen > 0) ? static_cast<size_t>(contentLen) : expectedBytes;
			if (total > 0 && total <= 64u * 1024u * 1024u)
				out.reserve(total);

			constexpr size_t CHUNK_SIZE = 64u * 1024u;
			std::vector<uint8_t> chunk(CHUNK_SIZE);
			for (;;)
			{
				if (cancel.load())
				{
					WinHttpCloseHandle(hRequest);
					WinHttpCloseHandle(hConnect);
					WinHttpCloseHandle(hSession);
					outError = "Tempo detection canceled.";
					return false;
				}
				DWORD avail = 0;
				if (!WinHttpQueryDataAvailable(hRequest, &avail))
				{
					WinHttpCloseHandle(hRequest);
					WinHttpCloseHandle(hConnect);
					WinHttpCloseHandle(hSession);
					outError = "Network error while downloading tempo model.";
					return false;
				}
				if (avail == 0)
					break;
				const DWORD toRead = std::min<DWORD>(avail, static_cast<DWORD>(CHUNK_SIZE));
				DWORD readBytes = 0;
				if (!WinHttpReadData(hRequest, chunk.data(), toRead, &readBytes))
				{
					WinHttpCloseHandle(hRequest);
					WinHttpCloseHandle(hConnect);
					WinHttpCloseHandle(hSession);
					outError = "Failed reading tempo model stream.";
					return false;
				}
				if (readBytes == 0)
					break;
				out.insert(out.end(), chunk.data(), chunk.data() + readBytes);
				if (out.size() > 80u * 1024u * 1024u)
				{
					WinHttpCloseHandle(hRequest);
					WinHttpCloseHandle(hConnect);
					WinHttpCloseHandle(hSession);
					outError = "Downloaded tempo model exceeded maximum expected size.";
					return false;
				}
				if (onProgress && total > 0)
				{
					const float f = std::clamp(static_cast<float>(out.size()) / static_cast<float>(total), 0.0f, 1.0f);
					onProgress(f, statusLabel);
				}
			}

			WinHttpCloseHandle(hRequest);
			WinHttpCloseHandle(hConnect);
			WinHttpCloseHandle(hSession);
			return true;
		}
#endif

		// ---- Protobuf helpers for ONNX ModelProto parsing ----
		constexpr int ONNX_FLOAT32 = 1;
		constexpr int ONNX_FLOAT16 = 10;

		bool readVarint(const uint8_t* buf, size_t size, size_t& pos, uint64_t& out)
		{
			out = 0;
			int shift = 0;
			while (pos < size && shift < 64)
			{
				const uint8_t byte = buf[pos++];
				out |= uint64_t(byte & 0x7fu) << shift;
				if ((byte & 0x80u) == 0u)
					return true;
				shift += 7;
			}
			return false;
		}

		bool skipField(const uint8_t* buf, size_t size, size_t& pos, int wireType)
		{
			if (wireType == 0) { uint64_t tmp = 0; return readVarint(buf, size, pos, tmp); }
			if (wireType == 1) { if (pos + 8 > size) return false; pos += 8; return true; }
			if (wireType == 2)
			{
				uint64_t len = 0;
				if (!readVarint(buf, size, pos, len) || pos + len > size) return false;
				pos += static_cast<size_t>(len);
				return true;
			}
			if (wireType == 5) { if (pos + 4 > size) return false; pos += 4; return true; }
			return false;
		}

		bool parseTensorProto(const uint8_t* buf, size_t start, size_t end, bool& keep, OnnxTensor& out, std::string& outError)
		{
			keep = false;
			out = {};
			std::vector<float> floatData;
			int64_t rawStart = -1;
			int64_t rawEnd = -1;

			size_t pos = start;
			while (pos < end)
			{
				uint64_t tag = 0;
				if (!readVarint(buf, end, pos, tag)) { outError = "Truncated TensorProto tag."; return false; }
				const int field = static_cast<int>(tag >> 3);
				const int wire = static_cast<int>(tag & 7u);
				if (field == 1 && wire == 0)
				{
					uint64_t d = 0;
					if (!readVarint(buf, end, pos, d)) return false;
					out.dims.push_back(static_cast<int64_t>(d));
				}
				else if (field == 1 && wire == 2)
				{
					uint64_t len = 0;
					if (!readVarint(buf, end, pos, len) || pos + len > end) return false;
					size_t p = pos;
					const size_t stop = pos + static_cast<size_t>(len);
					while (p < stop)
					{
						uint64_t d = 0;
						if (!readVarint(buf, stop, p, d)) return false;
						out.dims.push_back(static_cast<int64_t>(d));
					}
					pos = stop;
				}
				else if (field == 2 && wire == 0)
				{
					uint64_t dt = 0;
					if (!readVarint(buf, end, pos, dt)) return false;
					out.dataType = static_cast<int>(dt);
				}
				else if (field == 4 && wire == 5)
				{
					if (pos + 4 > end) return false;
					float v = 0.0f;
					std::memcpy(&v, buf + pos, 4);
					floatData.push_back(v);
					pos += 4;
				}
				else if (field == 4 && wire == 2)
				{
					uint64_t len = 0;
					if (!readVarint(buf, end, pos, len) || pos + len > end) return false;
					const size_t count = static_cast<size_t>(len) / 4u;
					for (size_t i = 0; i < count; ++i)
					{
						float v = 0.0f;
						std::memcpy(&v, buf + pos + i * 4u, 4);
						floatData.push_back(v);
					}
					pos += static_cast<size_t>(len);
				}
				else if (field == 8 && wire == 2)
				{
					uint64_t len = 0;
					if (!readVarint(buf, end, pos, len) || pos + len > end) return false;
					out.name.assign(reinterpret_cast<const char*>(buf + pos), static_cast<size_t>(len));
					pos += static_cast<size_t>(len);
				}
				else if (field == 9 && wire == 2)
				{
					uint64_t len = 0;
					if (!readVarint(buf, end, pos, len) || pos + len > end) return false;
					rawStart = static_cast<int64_t>(pos);
					rawEnd = static_cast<int64_t>(pos + len);
					pos += static_cast<size_t>(len);
				}
				else
				{
					if (!skipField(buf, end, pos, wire)) { outError = "Invalid TensorProto field."; return false; }
				}
			}

			if (out.dataType != ONNX_FLOAT32 && out.dataType != ONNX_FLOAT16)
				return true;

			size_t elemCount = 1;
			for (int64_t d : out.dims) elemCount *= static_cast<size_t>(std::max<int64_t>(0, d));

			if (rawStart >= 0)
			{
				const size_t byteLen = static_cast<size_t>(rawEnd - rawStart);
				const uint8_t* raw = buf + rawStart;
				if (out.dataType == ONNX_FLOAT32)
				{
					const size_t count = byteLen / 4u;
					out.data.resize(count);
					std::memcpy(out.data.data(), raw, count * 4u);
				}
				else
				{
					const size_t count = byteLen / 2u;
					out.data.resize(count);
					for (size_t i = 0; i < count; ++i)
					{
						uint16_t bits = 0;
						std::memcpy(&bits, raw + i * 2u, 2);
						out.data[i] = float16BitsToFloat32(bits);
					}
				}
			}
			else if (!floatData.empty())
			{
				out.data = std::move(floatData);
			}
			else
			{
				out.data.assign(elemCount, 0.0f);
			}

			keep = true;
			return true;
		}

		struct NodeRef
		{
			std::string op;
			std::vector<std::string> inputs;
			std::vector<std::string> outputs;
		};

		bool parseNodeProto(const uint8_t* buf, size_t start, size_t end, NodeRef& out)
		{
			size_t pos = start;
			while (pos < end)
			{
				uint64_t tag = 0;
				if (!readVarint(buf, end, pos, tag)) return false;
				const int field = static_cast<int>(tag >> 3);
				const int wire = static_cast<int>(tag & 7u);
				if (wire == 2 && (field == 1 || field == 2 || field == 4))
				{
					uint64_t len = 0;
					if (!readVarint(buf, end, pos, len) || pos + len > end) return false;
					std::string text(reinterpret_cast<const char*>(buf + pos), static_cast<size_t>(len));
					if (field == 1) out.inputs.push_back(std::move(text));
					else if (field == 2) out.outputs.push_back(std::move(text));
					else out.op = std::move(text);
					pos += static_cast<size_t>(len);
				}
				else
				{
					if (!skipField(buf, end, pos, wire)) return false;
				}
			}
			return true;
		}

		bool requireTensor(
			const std::unordered_map<std::string, OnnxTensor>& map,
			const std::string& name,
			std::initializer_list<int64_t> expectedDims,
			std::vector<float>& out,
			std::string& outError)
		{
			auto it = map.find(name);
			if (it == map.end())
			{
				outError = "Missing ONNX weight tensor " + name;
				return false;
			}
			const auto& t = it->second;
			if (t.dims.size() != expectedDims.size() || !std::equal(t.dims.begin(), t.dims.end(), expectedDims.begin()))
			{
				outError = "Unexpected shape for ONNX tensor " + name;
				return false;
			}
			out = t.data;
			return true;
		}

		bool requireMatMul(
			const std::vector<OnnxTensor>& list,
			size_t index,
			int64_t inDim,
			int64_t outDim,
			std::vector<float>& out,
			std::string& outError)
		{
			if (index >= list.size())
			{
				outError = "Missing MatMul weight at index " + std::to_string(index);
				return false;
			}
			const auto& t = list[index];
			if (t.dims.size() != 2 || t.dims[0] != inDim || t.dims[1] != outDim)
			{
				outError = "Mismatched MatMul weight shape at index " + std::to_string(index);
				return false;
			}
			out = t.data;
			return true;
		}

		bool parseModelConfigJson(const std::vector<uint8_t>& jsonBytes, ModelConfig& out, std::string& outError)
		{
			try
			{
				const auto j = nlohmann::json::parse(jsonBytes.begin(), jsonBytes.end());
				out.coarse = j.at("coarse").get<int>();
				out.encCtx = j.at("encCtx").get<int>();
				out.encReach = j.at("encReach").get<int>();
				out.encStretch = j.at("encStretch").get<int>();
				out.localLayers = j.at("localLayers").get<int>();
				out.localReach = j.at("localReach").get<int>();
				out.posStretch = j.at("posStretch").get<int>();
				out.tiles = j.at("tiles").get<int>();
				out.trunkForm = j.at("trunkForm").get<std::string>();
				out.trunkReaches = j.at("trunkReaches").get<std::vector<int>>();
				out.trunkTiles = j.at("trunkTiles").get<int>();
				out.trunkWidth = j.at("trunkWidth").get<int>();
				out.zw = j.at("zw").get<int>();
				out.graphs = j.at("graphs").get<std::vector<std::string>>();
				out.keys = j.at("keys").get<std::vector<std::string>>();
				out.graphBytes.clear();
				const auto& gb = j.at("graphBytes");
				for (const auto& name : out.graphs)
					out.graphBytes[name] = gb.at(name).get<uint32_t>();
				return true;
			}
			catch (const std::exception& ex)
			{
				outError = std::string("Invalid tempo model config.json: ") + ex.what();
				return false;
			}
		}
	}

	std::string sha256Hex(const uint8_t* data, size_t len)
	{
		Sha256Ctx ctx;
		if (data && len > 0) ctx.update(data, len);
		return ctx.finalizeHex();
	}

	float float16BitsToFloat32(uint16_t bits)
	{
		const uint32_t sign = static_cast<uint32_t>(bits & 0x8000u) << 16;
		const uint32_t exp = (bits >> 10) & 0x1fu;
		const uint32_t mant = bits & 0x03ffu;
		uint32_t outBits = 0;
		if (exp == 0u)
		{
			if (mant == 0u) outBits = sign;
			else
			{
				int e = -14;
				uint32_t m = mant;
				while ((m & 0x0400u) == 0u) { m <<= 1; --e; }
				m &= 0x03ffu;
				outBits = sign | (static_cast<uint32_t>(e + 127) << 23) | (m << 13);
			}
		}
		else if (exp == 31u) outBits = sign | 0x7f800000u | (mant << 13);
		else outBits = sign | ((exp - 15u + 127u) << 23) | (mant << 13);
		float out = 0.0f;
		std::memcpy(&out, &outBits, sizeof(out));
		return out;
	}

	uint16_t float32ToFloat16Bits(float value)
	{
		uint32_t bits = 0;
		std::memcpy(&bits, &value, sizeof(bits));
		const uint32_t sign = (bits >> 16) & 0x8000u;
		const uint32_t exp = (bits >> 23) & 0xffu;
		const uint32_t mant = bits & 0x7fffffu;
		if (exp == 255u) return static_cast<uint16_t>(mant != 0u ? (sign | 0x7e00u) : (sign | 0x7c00u));
		const int unbiased = static_cast<int>(exp) - 127;
		if (unbiased > 15) return static_cast<uint16_t>(sign | 0x7c00u);
		if (unbiased < -24) return static_cast<uint16_t>(sign);
		if (unbiased < -14)
		{
			const int shift = -14 - unbiased;
			const uint32_t fullMant = 0x800000u | mant;
			const uint32_t halfMant = fullMant >> (shift + 13);
			const uint32_t roundBit = (fullMant >> (shift + 12)) & 1u;
			const uint32_t sticky = (fullMant & ((1u << (shift + 12)) - 1u)) != 0u ? 1u : 0u;
			return static_cast<uint16_t>(sign | (halfMant + (roundBit & (sticky | (halfMant & 1u)))));
		}
		const uint32_t hExp = static_cast<uint32_t>(unbiased + 15);
		const uint32_t roundBit = (mant >> 12) & 1u;
		const uint32_t sticky = (mant & 0xfffu) != 0u ? 1u : 0u;
		const uint32_t hMant = (mant >> 13) + (roundBit & (sticky | ((mant >> 13) & 1u)));
		if (hMant == 0x400u) return static_cast<uint16_t>(hExp + 1u >= 31u ? (sign | 0x7c00u) : (sign | ((hExp + 1u) << 10)));
		return static_cast<uint16_t>(sign | (hExp << 10) | hMant);
	}

	float roundToFloat16(float value)
	{
		return float16BitsToFloat32(float32ToFloat16Bits(value));
	}

	bool parseOnnxGraph(ByteSpan bytes, OnnxParsedGraph& out, std::string& outError)
	{
		out = {};
		int64_t graphStart = -1;
		int64_t graphEnd = -1;
		size_t pos = 0;
		while (pos < bytes.size)
		{
			uint64_t tag = 0;
			if (!readVarint(bytes.data, bytes.size, pos, tag)) { outError = "Truncated ONNX model tag."; return false; }
			const int field = static_cast<int>(tag >> 3);
			const int wire = static_cast<int>(tag & 7u);
			if (field == 7 && wire == 2)
			{
				uint64_t len = 0;
				if (!readVarint(bytes.data, bytes.size, pos, len) || pos + len > bytes.size) { outError = "Truncated ONNX graph."; return false; }
				graphStart = static_cast<int64_t>(pos);
				graphEnd = static_cast<int64_t>(pos + len);
				break;
			}
			if (!skipField(bytes.data, bytes.size, pos, wire)) { outError = "Invalid ONNX field."; return false; }
		}
		if (graphStart < 0)
		{
			outError = "ONNX model is missing its graph section.";
			return false;
		}

		std::vector<NodeRef> nodes;
		pos = static_cast<size_t>(graphStart);
		const size_t end = static_cast<size_t>(graphEnd);
		while (pos < end)
		{
			uint64_t tag = 0;
			if (!readVarint(bytes.data, end, pos, tag)) { outError = "Truncated ONNX graph tag."; return false; }
			const int field = static_cast<int>(tag >> 3);
			const int wire = static_cast<int>(tag & 7u);
			if (field == 1 && wire == 2)
			{
				uint64_t len = 0;
				if (!readVarint(bytes.data, end, pos, len) || pos + len > end) return false;
				NodeRef n;
				if (!parseNodeProto(bytes.data, pos, pos + static_cast<size_t>(len), n)) return false;
				nodes.push_back(std::move(n));
				pos += static_cast<size_t>(len);
			}
			else if (field == 5 && wire == 2)
			{
				uint64_t len = 0;
				if (!readVarint(bytes.data, end, pos, len) || pos + len > end) return false;
				bool keep = false;
				OnnxTensor t;
				if (!parseTensorProto(bytes.data, pos, pos + static_cast<size_t>(len), keep, t, outError))
					return false;
				if (keep)
					out.initializers[t.name] = std::move(t);
				pos += static_cast<size_t>(len);
			}
			else
			{
				if (!skipField(bytes.data, end, pos, wire)) return false;
			}
		}

		std::unordered_map<std::string, std::string> castAlias;
		for (const auto& node : nodes)
		{
			if (node.op == "Cast" && node.inputs.size() >= 1 && node.outputs.size() >= 1)
			{
				if (out.initializers.count(node.inputs[0]))
					castAlias[node.outputs[0]] = node.inputs[0];
			}
			else if (node.op == "MatMul" && node.inputs.size() >= 2)
			{
				const std::string& rhs = node.inputs[1];
				auto aliasIt = castAlias.find(rhs);
				const std::string& resolved = (aliasIt != castAlias.end()) ? aliasIt->second : rhs;
				auto tIt = out.initializers.find(resolved);
				if (tIt != out.initializers.end())
					out.matMulWeights.push_back(tIt->second);
			}
		}
		return true;
	}

	bool extractEncWeights(ByteSpan bytes, EncWeights& out, std::string& outError)
	{
		OnnxParsedGraph g;
		if (!parseOnnxGraph(bytes, g, outError)) return false;

		struct BlockMeta { int idx, dim, freq, heads; const char* cosName; const char* sinName; };
		constexpr BlockMeta metas[3] = {
			{ 0, 32, 32, 1, "cos",   "sin"   },
			{ 1, 64, 16, 2, "cos_2", "sin_2" },
			{ 2, 128, 8, 4, "cos_4", "sin_4" }
		};

		out.blocks.clear();
		out.blocks.resize(3);
		for (int i = 0; i < 3; ++i)
		{
			const auto& m = metas[i];
			auto& b = out.blocks[i];
			b.dim = m.dim;
			b.freq = m.freq;
			b.heads = m.heads;
			const size_t base = static_cast<size_t>(i * 5);
			const std::string pfx = "n.frontend.blocks." + std::to_string(m.idx);
			if (!requireTensor(g.initializers, pfx + ".partial.attnF.norm.gamma", { m.dim }, b.attnGamma, outError) ||
				!requireMatMul(g.matMulWeights, base + 0, m.dim, m.dim * 3, b.qkvWeight, outError) ||
				!requireTensor(g.initializers, m.cosName, { m.freq, 32 }, b.cos, outError) ||
				!requireTensor(g.initializers, m.sinName, { m.freq, 32 }, b.sin, outError) ||
				!requireMatMul(g.matMulWeights, base + 1, m.dim, m.heads, b.gateWeight, outError) ||
				!requireTensor(g.initializers, pfx + ".partial.attnF.to_gates.bias", { m.heads }, b.gateBias, outError) ||
				!requireMatMul(g.matMulWeights, base + 2, m.dim, m.dim, b.outWeight, outError) ||
				!requireTensor(g.initializers, pfx + ".partial.ffF.net.0.gamma", { m.dim }, b.ffGamma, outError) ||
				!requireMatMul(g.matMulWeights, base + 3, m.dim, m.dim * 4, b.ff1Weight, outError) ||
				!requireTensor(g.initializers, pfx + ".partial.ffF.net.1.bias", { m.dim * 4 }, b.ff1Bias, outError) ||
				!requireMatMul(g.matMulWeights, base + 4, m.dim * 4, m.dim, b.ff2Weight, outError) ||
				!requireTensor(g.initializers, pfx + ".partial.ffF.net.4.bias", { m.dim }, b.ff2Bias, outError) ||
				!requireTensor(g.initializers, pfx + ".conv2d.weight__f16", { m.dim * 2, m.dim, 2, 3 }, b.convWeight, outError) ||
				!requireTensor(g.initializers, pfx + ".conv2d.weight_bias", { m.dim * 2 }, b.convBias, outError))
			{
				return false;
			}
		}

		return requireTensor(g.initializers, "n.frontend.stem.bn1d.weight", { 128 }, out.bn1dWeight, outError) &&
			   requireTensor(g.initializers, "n.frontend.stem.bn1d.bias", { 128 }, out.bn1dBias, outError) &&
			   requireTensor(g.initializers, "n.frontend.stem.bn1d.running_mean", { 128 }, out.bn1dMean, outError) &&
			   requireTensor(g.initializers, "n.frontend.stem.bn1d.running_var", { 128 }, out.bn1dVar, outError) &&
			   requireTensor(g.initializers, "n.frontend.stem.conv2d.weight", { 32, 1, 4, 3 }, out.stemConvWeight, outError) &&
			   requireTensor(g.initializers, "n.frontend.stem.conv2d.weight_bias", { 32 }, out.stemConvBias, outError) &&
			   requireMatMul(g.matMulWeights, 15, 1024, 256, out.linearWeight, outError) &&
			   requireTensor(g.initializers, "n.frontend.linear.bias", { 256 }, out.linearBias, outError);
	}

	bool extractSlidingLayerWeights(ByteSpan bytes, SlidingLayerKind kind, SlidingLayerWeights& out, std::string& outError)
	{
		out = {};
		OnnxParsedGraph g;
		if (!parseOnnxGraph(bytes, g, outError)) return false;

		if (!requireTensor(g.initializers, "layer.attn.norm.gamma", { 256 }, out.attnGamma, outError) ||
			!requireMatMul(g.matMulWeights, 0, 256, 768, out.qkvWeight, outError) ||
			!requireMatMul(g.matMulWeights, 1, 256, 8, out.gateWeight, outError) ||
			!requireTensor(g.initializers, "layer.attn.to_gates.bias", { 8 }, out.gateBias, outError) ||
			!requireMatMul(g.matMulWeights, 2, 256, 256, out.outWeight, outError) ||
			!requireTensor(g.initializers, "layer.ff.net.0.gamma", { 256 }, out.ffGamma, outError) ||
			!requireMatMul(g.matMulWeights, 3, 256, 1024, out.ff1Weight, outError) ||
			!requireTensor(g.initializers, "layer.ff.net.1.bias__f16", { 1024 }, out.ff1Bias, outError) ||
			!requireMatMul(g.matMulWeights, 4, 1024, 256, out.ff2Weight, outError) ||
			!requireTensor(g.initializers, "layer.ff.net.4.bias", { 256 }, out.ff2Bias, outError))
		{
			return false;
		}

		if (kind == SlidingLayerKind::Local || kind == SlidingLayerKind::LocalFinal)
		{
			bool found = false;
			for (const auto& [name, t] : g.initializers)
			{
				if (t.dims.size() == 3 && t.dims[0] == 384 && t.dims[1] == 16 && t.dims[2] == 2)
				{
					out.ropeAngles = t.data;
					found = true;
					break;
				}
			}
			if (!found) { outError = "Missing local rotary angle table."; return false; }
			if (kind == SlidingLayerKind::LocalFinal)
			{
				return requireTensor(g.initializers, "out_norm.gamma", { 256 }, out.outNormGamma, outError) &&
					   requireMatMul(g.matMulWeights, 5, 256, 2, out.beatBarWeight, outError) &&
					   requireTensor(g.initializers, "heads.beat_bar.bias", { 2 }, out.beatBarBias, outError);
			}
			return true;
		}

		bool found = false;
		for (const auto& [name, t] : g.initializers)
		{
			if (t.dims.size() == 2 && t.dims[0] == 1 && t.dims[1] == 16)
			{
				out.ropeFreqs = t.data;
				found = true;
				break;
			}
		}
		if (!found) { outError = "Missing trunk rotary frequency table."; return false; }
		if (kind == SlidingLayerKind::TrunkFirst)
		{
			return requireTensor(g.initializers, "n.start_vec", { 256 }, out.startVec, outError) &&
				   requireTensor(g.initializers, "n.end_vec", { 256 }, out.endVec, outError);
		}
		if (kind == SlidingLayerKind::TrunkFinal)
		{
			return requireTensor(g.initializers, "n.trunk_norm.gamma", { 256 }, out.trunkNormGamma, outError) &&
				   requireMatMul(g.matMulWeights, 5, 256, 24, out.tempoWeight, outError) &&
				   requireTensor(g.initializers, "n.heads.tempo.bias", { 24 }, out.tempoBias, outError);
		}
		return true;
	}

	bool extractDownWeights(ByteSpan bytes, Conv1dWeights& out, std::string& outError)
	{
		OnnxParsedGraph g;
		if (!parseOnnxGraph(bytes, g, outError)) return false;
		return requireTensor(g.initializers, "down.weight__f16", { 256, 256, 8 }, out.weight, outError) &&
			   requireTensor(g.initializers, "down.bias", { 256 }, out.bias, outError);
	}

	bool extractUpWeights(ByteSpan bytes, Conv1dWeights& out, std::string& outError)
	{
		OnnxParsedGraph g;
		if (!parseOnnxGraph(bytes, g, outError)) return false;
		return requireTensor(g.initializers, "up.weight__f16", { 256, 256, 8 }, out.weight, outError) &&
			   requireTensor(g.initializers, "up.bias", { 256 }, out.bias, outError);
	}

	bool loadOrDownloadAssets(
		ModelBundle& out,
		const std::atomic<bool>& cancel,
		const ProgressFn& onProgress,
		std::string& outError)
	{
		out = {};

		// 1. config.json
		std::vector<uint8_t> configBytes;
		if (!tryLoadVerifiedFromCache(CONFIG_FILENAME, CONFIG_SHA256, configBytes))
		{
#ifdef _WIN32
			if (onProgress) onProgress(0.01f, "Downloading tempo model config...");
			if (!winHttpDownload(CONFIG_URL, 1024, configBytes, cancel, onProgress, "Downloading tempo model config...", outError))
				return false;
			if (sha256Hex(configBytes.data(), configBytes.size()) != CONFIG_SHA256)
			{
				outError = "Tempo model config.json checksum mismatch.";
				return false;
			}
			saveToFirstWritableCache(CONFIG_FILENAME, configBytes);
#else
			outError = "Tempo model config.json not found in res/tempo-detect/.";
			return false;
#endif
		}

		if (!parseModelConfigJson(configBytes, out.config, outError))
			return false;

		if (cancel.load()) { outError = "Tempo detection canceled."; return false; }

		// 2. staged-17-f16.rten.onnx.bundle.br
		std::vector<uint8_t> packedBytes;
		if (!tryLoadVerifiedFromCache(BUNDLE_FILENAME, BUNDLE_SHA256, packedBytes, TOTAL_GRAPH_SHA256))
		{
#ifdef _WIN32
			if (onProgress) onProgress(0.02f, "Downloading tempo model (22.7 MB)...");
			if (!winHttpDownload(
				BUNDLE_URL,
				BUNDLE_BYTES,
				packedBytes,
				cancel,
				[&](float f, const char*) {
					if (onProgress) onProgress(0.02f + 0.90f * f, "Downloading tempo model (22.7 MB)...");
				},
				"Downloading tempo model (22.7 MB)...",
				outError))
			{
				return false;
			}
			const std::string dlHash = sha256Hex(packedBytes.data(), packedBytes.size());
			if (dlHash != BUNDLE_SHA256 && dlHash != TOTAL_GRAPH_SHA256)
			{
				outError = "Downloaded tempo model checksum mismatch.";
				return false;
			}
			saveToFirstWritableCache(BUNDLE_FILENAME, packedBytes);
#else
			outError = "Tempo model bundle not found in res/tempo-detect/.";
			return false;
#endif
		}

		if (cancel.load()) { outError = "Tempo detection canceled."; return false; }

		// 3. Decompress Brotli bundle
		if (onProgress) onProgress(0.94f, "Unpacking tempo model...");
		const std::string payloadHash = sha256Hex(packedBytes.data(), packedBytes.size());
		if (payloadHash == TOTAL_GRAPH_SHA256)
		{
			out.rawGraphs = std::move(packedBytes);
		}
		else if (payloadHash == BUNDLE_SHA256)
		{
			out.rawGraphs.resize(TOTAL_GRAPH_BYTES);
			size_t decodedSize = TOTAL_GRAPH_BYTES;
			const BrotliDecoderResult decRes = BrotliDecoderDecompress(
				packedBytes.size(),
				packedBytes.data(),
				&decodedSize,
				out.rawGraphs.data());
			if (decRes != BROTLI_DECODER_RESULT_SUCCESS || decodedSize != TOTAL_GRAPH_BYTES)
			{
				out.rawGraphs.clear();
				outError = "Failed to decompress tempo model bundle with Brotli.";
				return false;
			}
			packedBytes.clear();
			packedBytes.shrink_to_fit();

			if (sha256Hex(out.rawGraphs.data(), out.rawGraphs.size()) != TOTAL_GRAPH_SHA256)
			{
				out.rawGraphs.clear();
				outError = "Decompressed tempo model checksum mismatch.";
				return false;
			}
		}
		else
		{
			outError = "Tempo model bundle checksum mismatch.";
			return false;
		}

		if (cancel.load()) { outError = "Tempo detection canceled."; return false; }

		// 4. Slice & verify all 17 graphs
		size_t expectedTotal = 0;
		for (const auto& name : out.config.graphs)
		{
			auto it = out.config.graphBytes.find(name);
			if (it == out.config.graphBytes.end())
			{
				outError = "Missing graph byte size for " + name;
				return false;
			}
			expectedTotal += it->second;
		}
		if (out.rawGraphs.size() != expectedTotal)
		{
			outError = "Decompressed tempo model length mismatch.";
			return false;
		}

		size_t offset = 0;
		for (const auto& name : out.config.graphs)
		{
			const uint32_t sz = out.config.graphBytes[name];
			const uint8_t* ptr = out.rawGraphs.data() + offset;
			offset += sz;
			const char* pinned = findPinnedGraphHash(name);
			if (!pinned || sha256Hex(ptr, sz) != pinned)
			{
				out.rawGraphs.clear();
				out.graphs.clear();
				outError = "Tempo model graph checksum mismatch for " + name;
				return false;
			}
			out.graphs[name] = ByteSpan{ ptr, sz };
		}

		out.valid = true;
		if (onProgress) onProgress(1.0f, "Tempo model ready.");
		return true;
	}
}
