// SPDX-License-Identifier: GPL-3.0-only
//
// Copyright (C) 2024-2026 Momoku contributors
//
// This file is part of Momoku.
//
// Momoku is free software: you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation, version 3 of the License.
//
// Momoku is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with Momoku. If not, see <https://www.gnu.org/licenses/>.

#include "protocol/piskvork.h"
#include "move.h"
#include "vct.h"
#include "misc.h"
#include "nnue.h"
#include "position.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cmath>
#include <cstdlib>
#include <thread>
#include <chrono>
#include <cstdlib>
#include <iomanip>
#include <limits>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <vector>

#ifndef MOMOKU_VERSION
#define MOMOKU_VERSION "0.0.9"
#ifndef METER_ENGINE_VERSION
#define METER_ENGINE_VERSION "4.67"
#endif
#endif

namespace {

constexpr size_t MEBIBYTE = 1024ULL * 1024ULL;
constexpr size_t MIN_HASH_MB = 16;
constexpr size_t DEFAULT_PISKVORK_MEMORY_MB = 350;
constexpr int64_t UNLIMITED_TIME_LEFT = 2147483647LL;

std::string_view trim_sv(std::string_view s) {
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front())))
		s.remove_prefix(1);
	while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back())))
		s.remove_suffix(1);
	return s;
}

std::string to_upper_ascii(std::string_view s) {
	std::string out;
	out.reserve(s.size());
	for (unsigned char c : s)
		out.push_back(static_cast<char>(std::toupper(c)));
	return out;
}

template <typename T> std::optional<T> parse_int(std::string_view text) {
	text = trim_sv(text);
	if (text.empty())
		return std::nullopt;
	T val{};
	const auto [end, ec] = std::from_chars(text.data(), text.data() + text.size(), val);
	if (ec != std::errc{} || end != text.data() + text.size())
		return std::nullopt;
	return val;
}

std::vector<std::string_view> split_ws(std::string_view s) {
	std::vector<std::string_view> tokens;
	size_t i = 0;
	while (i < s.size()) {
		while (i < s.size() && std::isspace(static_cast<unsigned char>(s[i])))
			++i;
		if (i >= s.size())
			break;
		const size_t start = i;
		while (i < s.size() && !std::isspace(static_cast<unsigned char>(s[i])))
			++i;
		tokens.push_back(s.substr(start, i - start));
	}
	return tokens;
}

bool parse_xy(std::string_view token, int boardSize, Square& out) {
	token = trim_sv(token);
	const size_t comma = token.find(',');
	if (comma == std::string_view::npos || comma == 0 || comma + 1 >= token.size() ||
		token.find(',', comma + 1) != std::string_view::npos)
		return false;
	auto x = parse_int<int>(token.substr(0, comma));
	auto y = parse_int<int>(token.substr(comma + 1));
	if (!x || !y || *x < 0 || *x >= boardSize || *y < 0 || *y >= boardSize)
		return false;
	out = Square(*x, *y);
	return true;
}

std::string format_alg_square(Square sq) {
	if (sq == Square::NONE)
		return "(NONE)";
	return std::string(1, static_cast<char>('A' + sq.x())) + std::to_string(sq.y() + 1);
}

std::string format_ev_value(Value v) {
	if (!is_valid(v))
		return "0";
	if (is_win(v)) {
		const int plies = std::max(1, VALUE_MATE - v);
		return "+M" + std::to_string(plies);
	}
	if (is_loss(v)) {
		const int plies = std::max(1, VALUE_MATE + v);
		return "-M" + std::to_string(plies);
	}
	return std::to_string(v);
}

std::string format_nodes_compact(uint64_t n) {
	if (n >= 1'000'000ULL) {
		std::ostringstream os;
		os << (n / 1'000'000ULL) << '.' << ((n % 1'000'000ULL) / 100'000ULL) << 'M';
		return os.str();
	}
	if (n >= 10'000ULL)
		return std::to_string(n / 1'000ULL) + "K";
	return std::to_string(n);
}

std::filesystem::path env_path(const char* name) {
	const char* v = std::getenv(name);
	if (!v || !*v)
		return {};
	return std::filesystem::path(v);
}

bool is_internal_token(const std::filesystem::path& p) {
	const std::string s = p.string();
	return s == "<internal>" || s == "default";
}

bool is_occupied(const std::vector<Square>& moves, Square sq) {
	return std::find(moves.begin(), moves.end(), sq) != moves.end();
}

} // namespace

size_t PiskvorkSession::initial_hash_bytes(const Config& config, const Limits& limits) {
	// Start at the minimum 16 MiB TT unless --hash was passed explicitly so
	// hosts that immediately send INFO MAX_MEMORY (e.g. 64 MiB) never see an
	// upfront 300 MiB working-set spike on startup.
	const size_t mb =
		(config.initialHashMb > 0) ? std::clamp(config.initialHashMb, MIN_HASH_MB, limits.maxHashMb) : MIN_HASH_MB;
	return mb * MEBIBYTE;
}

bool PiskvorkSession::looks_like_piskvork_command(std::string_view line) {
	line = trim_sv(line);
	if (line.empty())
		return false;
	size_t sp = 0;
	while (sp < line.size() && !std::isspace(static_cast<unsigned char>(line[sp])))
		++sp;
	const std::string cmd = to_upper_ascii(line.substr(0, sp));
	return cmd == "START" || cmd == "RECTSTART" || cmd == "ABOUT" || cmd == "INFO" || cmd == "RESTART" ||
		   cmd == "BEGIN" || cmd == "TURN" || cmd == "BOARD" || cmd == "YXBOARD" || cmd == "TAKEBACK" || cmd == "END" ||
		   cmd == "YXHASHCLEAR" || cmd == "YXSHOWHASHUSAGE" || cmd == "YXSHOWFORBID" || cmd == "YXSTOP" ||
		   cmd == "SWAP2BOARD";
}

PiskvorkSession::PiskvorkSession(LineEmitter emitLine) : PiskvorkSession(std::move(emitLine), Config{}) {}

PiskvorkSession::PiskvorkSession(LineEmitter emitLine, Config config, Limits limits)
	: engine_(initial_hash_bytes(config, limits)), emitLine_(std::move(emitLine)), config_(std::move(config)),
	  limits_(limits) {
	attach_callbacks();
	apply_initial_config();
}

PiskvorkSession::~PiskvorkSession() {
	++vctGen_;
	vctCancel_.store(true, std::memory_order_relaxed);
	if (vctThread_.joinable())
		vctThread_.join();
	engine_.stop();
	engine_.wait_for_search_finished();
}

void PiskvorkSession::emit(const std::string& line) const {
	if (!emitLine_)
		return;
	std::lock_guard<std::mutex> lock(emitMutex_);
	emitLine_(line);
}

size_t PiskvorkSession::reserved_memory_mb() const {
	// Reserve realistic headroom for process image, per-thread search stacks/histories,
	// per-thread dual-perspective NNUE Evaluators (~6.5 MiB for 2x Accumulator),
	// the root-search NNUE policy cache (~1 MiB shared across all workers),
	// and shared Mix9SVQ weights (codebook 16 MiB + mapping_index 1.69 MiB + FC layers:
	// ~22 MiB single network, ~40 MiB dual Renju pair).
	const size_t threads = std::max<size_t>(1, static_cast<size_t>(engine_.get_options()["Threads"]));
	const size_t perThreadMb = explicitClassical_ ? 4 : 8;
	const size_t baseAndThreadsMb = 12 + perThreadMb * threads;
	size_t nnueMb = 0;
	if (!explicitClassical_) {
		const bool dualNetwork = (engine_.rule() == Rule::Renju);
		nnueMb = (dualNetwork ? 40 : 22) + 2;
	}
	return baseAndThreadsMb + nnueMb;
}

void PiskvorkSession::apply_memory_limit() {
	engine_.wait_for_search_finished();
	const size_t reservedMb = reserved_memory_mb();
	size_t targetMb = MIN_HASH_MB;

	if (maxMemoryBudgetBytes_ > 0) {
		const size_t totalMb = maxMemoryBudgetBytes_ / MEBIBYTE;
		const size_t maxAllowedTtMb = (totalMb > reservedMb) ? (totalMb - reservedMb) : MIN_HASH_MB;
		targetMb = (requestedHashMb_ > 0) ? std::min(requestedHashMb_, maxAllowedTtMb) : maxAllowedTtMb;
	} else if (requestedHashMb_ > 0) {
		targetMb = requestedHashMb_;
	} else {
		targetMb = (DEFAULT_PISKVORK_MEMORY_MB > reservedMb) ? (DEFAULT_PISKVORK_MEMORY_MB - reservedMb) : MIN_HASH_MB;
	}

	targetMb = std::clamp(targetMb, MIN_HASH_MB, limits_.maxHashMb);
	if (engine_.hash_size_mb() != targetMb)
		engine_.set_options("max_memory", targetMb * MEBIBYTE);
}

void PiskvorkSession::attach_callbacks() {
	engine_.set_on_update_no_moves([this](const InfoShort& info) {
		if (showDetail_.load(std::memory_order_relaxed) <= 0)
			return;
		std::ostringstream out;
		out << "MESSAGE depth " << info.depth << "-0 ev " << format_ev_value(info.score)
			<< " n 0 n/ms 0 tm 0 pv (NONE)";
		emit(out.str());
	});

	engine_.set_on_iter([](const InfoIteration&) {});

	engine_.set_on_update_full([this](const InfoFull& info) {
		if (meterProto_) {
			if (showDetail_.load(std::memory_order_relaxed) > 0)
				emit_meter_pv_block(info);
			return;
		}
		if (showDetail_.load(std::memory_order_relaxed) <= 0 || info.multiPV > 1)
			return;
		std::ostringstream out;
		out << "MESSAGE depth " << info.depth << '-' << info.selDepth << " ev " << format_ev_value(info.score) << " n "
			<< format_nodes_compact(info.nodes) << " n/ms " << (info.nps / 1000) << " tm " << info.timeMs << " pv";
		if (info.pv.empty()) {
			out << " (NONE)";
		} else {
			for (Square sq : info.pv)
				out << ' ' << format_alg_square(sq);
		}
		emit(out.str());
	});

	engine_.set_on_bestmove([this](const std::vector<RootMove>& rootMoves) {
		const Square bestMove =
			(!rootMoves.empty() && !rootMoves.front().pv.empty()) ? rootMoves.front().pv.front() : Square::NONE;
		if (meterProto_) {
			Square bm = bestMove;
			if (bm == Square::NONE) {
				std::lock_guard<std::mutex> lk(stateMutex_);
				for (int i = 0; i < 225; ++i) {
					Square s(i % 15, i / 15);
					if (!is_occupied(moves_, s)) { bm = s; break; }
				}
				if (bm == Square::NONE) bm = Square(7, 7);
			}
			std::string mreply;
			{
				std::lock_guard<std::mutex> lock(stateMutex_);
				const auto finishedAt = std::chrono::steady_clock::now();
				if (activeSearchHasMatchClock_) {
					const int64_t elapsedMs =
						std::chrono::duration_cast<std::chrono::milliseconds>(finishedAt - activeSearchStartTime_).count();
					timeLeftMs_ = std::max<int64_t>(0, activeSearchEffectiveTimeLeft_ - elapsedMs + activeSearchTimeIncrement_);
					timeLeftSet_ = true;
					timeLeftConsumed_ = true;
				}
				if (!suppressBestMove_.load(std::memory_order_acquire)) {
					if (meterAdvanceBoard_ && !is_occupied(moves_, bm))
						moves_.push_back(bm);
					mreply = bm.gomocupMove();
				}
			}
			if (!mreply.empty())
				emit(mreply);
			return;
		}
		const auto finishedAt = std::chrono::steady_clock::now();
		std::string reply;
		{
			std::lock_guard<std::mutex> lock(stateMutex_);
			if (activeSearchHasMatchClock_) {
				const int64_t elapsedMs =
					std::chrono::duration_cast<std::chrono::milliseconds>(finishedAt - activeSearchStartTime_).count();
				timeLeftMs_ =
					std::max<int64_t>(0, activeSearchEffectiveTimeLeft_ - elapsedMs + activeSearchTimeIncrement_);
				timeLeftSet_ = true;
				timeLeftConsumed_ = true;
			}
			if (!suppressBestMove_.load(std::memory_order_acquire)) {
				if (bestMove == Square::NONE) {
					reply = "ERROR No legal moves";
				} else {
					moves_.push_back(bestMove);
					reply = bestMove.gomocupMove();
				}
			}
		}
		if (!reply.empty())
			emit(reply);
	});
}

void PiskvorkSession::apply_initial_config() {
	if (config_.initialRule != Rule::Freestyle) {
		std::string err;
		engine_.set_rule(config_.initialRule, err);
	}
	if (config_.initialHashMb > 0) {
		requestedHashMb_ = std::clamp(config_.initialHashMb, MIN_HASH_MB, limits_.maxHashMb);
		memoryConfigured_ = true;
	}
	if (config_.initialThreads > 0) {
		const size_t th = std::clamp(config_.initialThreads, size_t(1), limits_.maxThreads);
		engine_.set_options("Threads", th);
	}
}

bool PiskvorkSession::try_load_weights_from_dir(const std::filesystem::path& dir, Rule rule) {
	if (dir.empty())
		return false;
	std::error_code ec;
	if (!std::filesystem::is_directory(dir, ec))
		return false;

	std::string err;
	if (rule == Rule::Renju) {
		const auto blackPath = dir / "mix9svqrenju_bs15_black.bin.lz4";
		const auto whitePath = dir / "mix9svqrenju_bs15_white.bin.lz4";
		if (std::filesystem::is_regular_file(blackPath, ec) && std::filesystem::is_regular_file(whitePath, ec)) {
			if (engine_.load_nnue_pair(blackPath, whitePath, err)) {
				explicitClassical_ = false;
				emit("MESSAGE Loaded Mix9SVQ NNUE (renju): " + blackPath.filename().string() + " + " +
					 whitePath.filename().string());
				return true;
			}
			emit("MESSAGE Failed to load Renju NNUE: " + err);
		}
		return false;
	}

	const char* fname = (rule == Rule::Standard) ? "mix9svqstandard_bs15.bin.lz4" : "mix9svqfreestyle_bsmix.bin.lz4";
	const auto weightPath = dir / fname;
	if (std::filesystem::is_regular_file(weightPath, ec)) {
		if (engine_.load_nnue(weightPath, err)) {
			explicitClassical_ = false;
			emit("MESSAGE Loaded Mix9SVQ NNUE: " + weightPath.filename().string());
			return true;
		}
		emit("MESSAGE Failed to load NNUE: " + err);
	}
	return false;
}

bool PiskvorkSession::ensure_nnue_loaded(bool forceReload, std::string& errorOut) {
	errorOut.clear();
	const Rule curRule = engine_.rule();
	if (!forceReload && nnueAttemptedForRule_ && nnueAttemptedRule_ == curRule) {
		if (!lastNnueOk_) {
			errorOut = lastNnueError_;
			return false;
		}
		return true;
	}

	nnueAttemptedForRule_ = true;
	nnueAttemptedRule_ = curRule;
	lastNnueOk_ = true;
	lastNnueError_.clear();

	auto failExplicit = [&](std::string msg) {
		lastNnueOk_ = false;
		lastNnueError_ = std::move(msg);
		errorOut = lastNnueError_;
		return false;
	};

	std::string err;
	// 1. Explicit CLI / INFO / environment overrides (fail closed — never fall back silently).
	if (!config_.nnueFile.empty() && is_internal_token(config_.nnueFile)) {
		if (!engine_.load_nnue(config_.nnueFile, err))
			return failExplicit("Failed to switch to classical evaluation: " + err);
		explicitClassical_ = true;
		emit("MESSAGE Using classical evaluation (<internal>)");
		return true;
	}
	if (curRule == Rule::Renju) {
		if (!config_.nnueFile.empty()) {
			if (!engine_.load_nnue(config_.nnueFile, err))
				return failExplicit("Failed to load Renju NNUE: " + err);
			explicitClassical_ = false;
			emit("MESSAGE Loaded Mix9SVQ NNUE: " + config_.nnueFile.filename().string());
			return true;
		}
		const auto b = !config_.nnueBlackFile.empty() ? config_.nnueBlackFile : env_path("MOMOKU_NNUE_BLACK_WEIGHT");
		const auto w = !config_.nnueWhiteFile.empty() ? config_.nnueWhiteFile : env_path("MOMOKU_NNUE_WHITE_WEIGHT");
		if (!b.empty() || !w.empty()) {
			if (b.empty() || w.empty()) {
				return failExplicit(
					"Incomplete Renju NNUE config: both black and white weight paths must be specified");
			}
			if (is_internal_token(b) && is_internal_token(w)) {
				if (!engine_.load_nnue_pair(b, w, err))
					return failExplicit("Failed to switch to classical evaluation: " + err);
				explicitClassical_ = true;
				emit("MESSAGE Using classical evaluation (<internal>)");
				return true;
			}
			if (is_internal_token(b) || is_internal_token(w)) {
				return failExplicit(
					"Invalid Renju NNUE config: specify both weight files or <internal> for both sides");
			}
			if (!engine_.load_nnue_pair(b, w, err))
				return failExplicit("Failed to load Renju NNUE: " + err);
			explicitClassical_ = false;
			emit("MESSAGE Loaded Mix9SVQ NNUE (renju): " + b.filename().string() + " + " + w.filename().string());
			return true;
		}
	} else {
		const auto p = !config_.nnueFile.empty() ? config_.nnueFile : env_path("MOMOKU_NNUE_WEIGHT");
		if (!p.empty()) {
			if (is_internal_token(p)) {
				if (!engine_.load_nnue(p, err))
					return failExplicit("Failed to switch to classical evaluation: " + err);
				explicitClassical_ = true;
				emit("MESSAGE Using classical evaluation (<internal>)");
				return true;
			}
			if (!engine_.load_nnue(p, err))
				return failExplicit("Failed to load NNUE: " + err);
			explicitClassical_ = false;
			emit("MESSAGE Loaded Mix9SVQ NNUE: " + p.filename().string());
			return true;
		}
	}

	if (explicitClassical_)
		return true;
	if (!forceReload && Nnue::enabled() && Nnue::supportsRule(curRule))
		return true;

	// 2. Local directory discovery (MOMOKU_NNUE_DIR -> exeDir -> cwd)
	std::error_code ec;
	const auto cwd = std::filesystem::current_path(ec);
	const std::vector<std::filesystem::path> dirs = {
		env_path("MOMOKU_NNUE_DIR"),
		config_.exeDir,
		config_.exeDir.empty() ? std::filesystem::path{} : config_.exeDir / "weights",
		cwd,
		cwd.empty() ? std::filesystem::path{} : cwd / "weights",
	};
	for (const auto& d : dirs) {
		if (try_load_weights_from_dir(d, curRule))
			return true;
	}
	return true;
}

void PiskvorkSession::cancel_active_search() {
	suppressBestMove_.store(true, std::memory_order_release);
	engine_.stop();
	engine_.wait_for_search_finished();
	suppressBestMove_.store(false, std::memory_order_release);
}

void PiskvorkSession::handle_start(int width, int height) {
	cancel_active_search();
	if (width != RULE_BOARD_SIZE || height != RULE_BOARD_SIZE) {
		emit("ERROR Unsupported board size (only 15x15 is supported)");
		return;
	}
	std::string nnueErr;
	if (!ensure_nnue_loaded(/*forceReload=*/false, nnueErr)) {
		started_ = false;
		emit("ERROR " + nnueErr);
		return;
	}
	// Keep the initial 16 MiB TT until explicit memory config arrives (c-gomoku-cli
	// sends INFO MAX_MEMORY after START -> OK) or until the first search starts.
	if (memoryConfigured_)
		apply_memory_limit();
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		boardSize_ = width;
		started_ = true;
		moves_.clear();
		if (timeLeftConsumed_) {
			timeLeftSet_ = false;
			timeLeftConsumed_ = false;
		}
	}
	engine_.search_clear();
	emit("OK");
}

void PiskvorkSession::handle_restart() {
	cancel_active_search();
	std::string nnueErr;
	if (!ensure_nnue_loaded(/*forceReload=*/false, nnueErr)) {
		started_ = false;
		emit("ERROR " + nnueErr);
		return;
	}
	if (memoryConfigured_)
		apply_memory_limit();
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		if (!started_) {
			boardSize_ = RULE_BOARD_SIZE;
			started_ = true;
		}
		moves_.clear();
		if (timeLeftConsumed_) {
			timeLeftSet_ = false;
			timeLeftConsumed_ = false;
		}
	}
	engine_.search_clear();
	emit("OK");
}

void PiskvorkSession::handle_begin() {
	engine_.wait_for_search_finished();
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		if (!started_) {
			emit("ERROR Game not started");
			return;
		}
		if (!moves_.empty()) {
			emit("ERROR Board is not empty");
			return;
		}
	}
	start_search_async();
}

void PiskvorkSession::handle_turn(std::string_view arg) {
	engine_.wait_for_search_finished();
	std::string nnueErr;
	if (!ensure_nnue_loaded(/*forceReload=*/false, nnueErr)) {
		emit("ERROR " + nnueErr);
		return;
	}
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		if (!started_) {
			emit("ERROR Game not started");
			return;
		}
		Square sq = Square::NONE;
		if (!parse_xy(arg, boardSize_, sq)) {
			emit("ERROR Invalid coordinates");
			return;
		}
		if (is_occupied(moves_, sq)) {
			emit("ERROR Square is already occupied");
			return;
		}
		if (engine_.rule() == Rule::Renju && (moves_.size() % 2 == 0)) {
			Position pos(boardSize_, false, Rule::Renju);
			for (Square m : moves_)
				pos.make_move(m);
			if (pos.isForbidden(sq)) {
				emit("ERROR Forbidden move in Renju");
				return;
			}
		}
		moves_.push_back(sq);
	}
	start_search_async();
}

void PiskvorkSession::handle_takeback(std::string_view arg) {
	engine_.wait_for_search_finished();
	std::lock_guard<std::mutex> lock(stateMutex_);
	if (!started_ || moves_.empty()) {
		emit("ERROR Board is empty");
		return;
	}
	Square sq = Square::NONE;
	if (!parse_xy(arg, boardSize_, sq) || moves_.back() != sq) {
		emit("ERROR Takeback square does not match last move");
		return;
	}
	moves_.pop_back();
	emit("OK");
}

void PiskvorkSession::handle_info(std::string_view args) {
	args = trim_sv(args);
	if (args.empty())
		return;
	size_t sp = 0;
	while (sp < args.size() && !std::isspace(static_cast<unsigned char>(args[sp])))
		++sp;
	const std::string key = to_upper_ascii(args.substr(0, sp));
	const std::string_view val = trim_sv(args.substr(sp));

	if (key == "SHOW_DETAIL") {
		if (auto v = parse_int<int>(val))
			showDetail_.store(std::clamp(*v, 0, 3), std::memory_order_relaxed);
		return;
	}

	// ---- Meter Gomoku fused options (scientific mapping to Momoku parameters) ----
	if (key == "METER_PROTO") {
		if (auto v = parse_int<int>(val)) meterProto_ = (*v != 0);
		return;
	}
	if (key == "CAUTION_FACTOR") {
		if (auto v = parse_int<int>(val)) meterCandRange_ = std::clamp(*v, 0, 5);
		return;
	}
	if (key == "SWAPABLE") {
		if (auto v = parse_int<int>(val)) {
			meterSwapable_ = (*v != 0) ? 1 : 0;
			engine_.set_options("swapable", static_cast<size_t>(meterSwapable_));
		}
		return;
	}
	if (key == "MULTI_PV_DEEP") {
		if (auto v = parse_int<int>(val)) meterMultiPvDeep_ = std::clamp(*v, 1, 64);
		return;
	}
	if (key == "DEEP_ANALYSIS") {
		// Accuracy-first offline analysis (review batches / Exact profile): use the whole
		// budget as a pure movetime limit and suppress the match-play proven-win early stop.
		if (auto v = parse_int<int>(val)) deepAnalysis_ = (*v != 0);
		return;
	}
	if (key == "VCT_RECON" || key == "PONDERING" || key == "ANALYSIS" || key == "USEDATABASE") {
		// Accepted explicitly; Momoku's search derives time/infinite mode from TIMEOUT_TURN/TIMEOUT_MATCH and limits.
		return;
	}
	if (key == "VCT_RECON_DEPTH") {
		if (auto v = parse_int<int>(val)) vctReconDepth_ = std::clamp(*v, 1, 32);
		return;
	}
	if (key == "VCT_RECON_NODES") {
		if (auto v = parse_int<int64_t>(val)) vctReconNodes_ = std::clamp<int64_t>(*v, 65536, 12000000);
		return;
	}
	if (key == "VCT_ATTACKER") {
		if (auto v = parse_int<int>(val)) vctAttacker_ = std::clamp(*v, 0, 2);
		return;
	}
	if (key == "VCT_TIME") {
		if (auto v = parse_int<int>(val)) vctTimeMs_ = std::clamp(*v, 0, 60000);
		return;
	}
	if (key == "VCT_RECON_FOURS") {
		if (auto v = parse_int<int>(val)) vctReconFours_ = (*v != 0) ? 1 : 0;
		return;
	}
	if (key == "WEIGHTS") {
		const std::string w = to_upper_ascii(val);
		meter_apply_weights(w == "CLASSIC" || w == "0");
		return;
	}

	if (key == "TIMEOUT_TURN") {
		if (auto v = parse_int<int64_t>(val)) {
			std::lock_guard<std::mutex> lock(stateMutex_);
			timeoutTurnMs_ = std::max<int64_t>(0, *v);
			timeoutTurnSet_ = true;
		}
	} else if (key == "TIMEOUT_MATCH") {
		if (auto v = parse_int<int64_t>(val)) {
			std::lock_guard<std::mutex> lock(stateMutex_);
			timeoutMatchMs_ = std::max<int64_t>(0, *v);
			timeoutMatchSet_ = true;
			if (timeLeftConsumed_) {
				timeLeftSet_ = false;
				timeLeftConsumed_ = false;
			}
		}
	} else if (key == "TIME_LEFT") {
		if (auto v = parse_int<int64_t>(val)) {
			std::lock_guard<std::mutex> lock(stateMutex_);
			timeLeftMs_ = *v;
			timeLeftSet_ = true;
			timeLeftConsumed_ = false;
		}
	} else if (key == "TIME_INCREMENT") {
		if (auto v = parse_int<int64_t>(val)) {
			std::lock_guard<std::mutex> lock(stateMutex_);
			timeIncrementMs_ = std::max<int64_t>(0, *v);
		}
	} else if (key == "MAX_DEPTH") {
		if (auto v = parse_int<int>(val)) {
			std::lock_guard<std::mutex> lock(stateMutex_);
			// Gomocup MAX_DEPTH is in full plies; Momoku limits.depth is in half-plies (2x).
			// 0 = unlimited (searches up to MAX_DEPTH_HALF); positive plies clamped to physical 225-ply board limit.
			maxDepth_ = (*v <= 0) ? 0 : std::clamp(*v, 1, 225) * 2;
		}
	} else if (key == "MAX_NODE") {
		// Yixin-Board sends -1 (or ULLONG_MAX) to clear an earlier node limit.
		std::lock_guard<std::mutex> lock(stateMutex_);
		if (auto sv = parse_int<int64_t>(val); sv && *sv < 0) {
			maxNodes_ = 0;
		} else if (auto uv = parse_int<uint64_t>(val)) {
			maxNodes_ = (*uv == std::numeric_limits<uint64_t>::max()) ? 0 : static_cast<size_t>(*uv);
		}
	} else if (key == "MAX_MEMORY") {
		if (auto v = parse_int<int64_t>(val)) {
			maxMemoryBudgetBytes_ = (*v > 0) ? static_cast<size_t>(*v) : 0;
			memoryConfigured_ = true;
			if (meterProto_ && engine_.is_searching()) {
				pendingMemDirty_ = true;
				emit("MESSAGE MAX_MEMORY deferred until next search starts (live analysis keeps running)");
			} else {
				engine_.wait_for_search_finished();
				apply_memory_limit();
			}
		}
	} else if (key == "HASH_SIZE") {
		// Yixin-Board extension: TT size in KiB (still capped by MAX_MEMORY if set).
		if (auto v = parse_int<int64_t>(val); v && *v > 0) {
			requestedHashMb_ = std::clamp(static_cast<size_t>(*v / 1024LL), MIN_HASH_MB, limits_.maxHashMb);
			memoryConfigured_ = true;
			if (meterProto_ && engine_.is_searching()) {
				pendingMemDirty_ = true;
				emit("MESSAGE HASH_SIZE deferred until next search starts (live analysis keeps running)");
			} else {
				engine_.wait_for_search_finished();
				apply_memory_limit();
			}
		}
	} else if (key == "THREAD_NUM") {
		if (auto v = parse_int<int64_t>(val); v && *v >= 1) {
			const int th = std::clamp(static_cast<int>(*v), 1, static_cast<int>(limits_.maxThreads));
			if (meterProto_ && engine_.is_searching()) {
				pendingThreads_ = th;
				emit("MESSAGE THREAD_NUM deferred until next search starts (live analysis keeps running)");
			} else {
				engine_.wait_for_search_finished();
				engine_.set_options("Threads", static_cast<size_t>(th));
				if (memoryConfigured_)
					apply_memory_limit();
			}
		}
	} else if (key == "RULE") {
		if (auto v = parse_int<int>(val)) {
			Rule target = Rule::Freestyle;
			if (*v == 1)
				target = Rule::Standard;
			else if (*v == 2 || *v == 4)
				target = Rule::Renju;
			else
				target = Rule::Freestyle;
			engine_.wait_for_search_finished();
			if (target != engine_.rule()) {
				std::string err;
				engine_.set_rule(target, err);
				{
					std::lock_guard<std::mutex> lock(stateMutex_);
					moves_.clear();
				}
				engine_.search_clear();
				nnueAttemptedForRule_ = false;
				if (started_) {
					std::string nnueErr;
					if (!ensure_nnue_loaded(/*forceReload=*/false, nnueErr))
						emit("ERROR " + nnueErr);
				}
				if (memoryConfigured_)
					apply_memory_limit();
			}
		}
	} else if (key == "NNUE_FILE") {
		if (!val.empty()) {
			engine_.wait_for_search_finished();
			config_.nnueFile = std::filesystem::path(std::string(val));
			explicitClassical_ = is_internal_token(config_.nnueFile);
			nnueAttemptedForRule_ = false;
			if (started_) {
				std::string nnueErr;
				if (!ensure_nnue_loaded(/*forceReload=*/true, nnueErr))
					emit("ERROR " + nnueErr);
				if (memoryConfigured_)
					apply_memory_limit();
			}
		}
	} else if (key == "NNUE_BLACK_FILE") {
		if (!val.empty()) {
			engine_.wait_for_search_finished();
			config_.nnueBlackFile = std::filesystem::path(std::string(val));
			if (!is_internal_token(config_.nnueBlackFile))
				explicitClassical_ = false;
			nnueAttemptedForRule_ = false;
			const auto w =
				!config_.nnueWhiteFile.empty() ? config_.nnueWhiteFile : env_path("MOMOKU_NNUE_WHITE_WEIGHT");
			if (started_ && engine_.rule() == Rule::Renju && !w.empty()) {
				std::string nnueErr;
				if (!ensure_nnue_loaded(/*forceReload=*/true, nnueErr))
					emit("ERROR " + nnueErr);
				if (memoryConfigured_)
					apply_memory_limit();
			}
		}
	} else if (key == "NNUE_WHITE_FILE") {
		if (!val.empty()) {
			engine_.wait_for_search_finished();
			config_.nnueWhiteFile = std::filesystem::path(std::string(val));
			if (!is_internal_token(config_.nnueWhiteFile))
				explicitClassical_ = false;
			nnueAttemptedForRule_ = false;
			const auto b =
				!config_.nnueBlackFile.empty() ? config_.nnueBlackFile : env_path("MOMOKU_NNUE_BLACK_WEIGHT");
			if (started_ && engine_.rule() == Rule::Renju && !b.empty()) {
				std::string nnueErr;
				if (!ensure_nnue_loaded(/*forceReload=*/true, nnueErr))
					emit("ERROR " + nnueErr);
				if (memoryConfigured_)
					apply_memory_limit();
			}
		}
	}
	// Standard Piskvork/Yixin no-op INFO keys (GAME_TYPE, FOLDER, PONDERING, EVALUATE,
	// CAUTION_FACTOR, THREAD_SPLIT_DEPTH, CHECKMATE, NBESTSYM, VCTHREAD, USEDATABASE, SWAPABLE)
	// are accepted silently per protocol.
}

void PiskvorkSession::handle_show_forbid() const {
	std::vector<Square> snapshot;
	bool isStarted = false;
	int bSize = RULE_BOARD_SIZE;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		snapshot = moves_;
		isStarted = started_;
		bSize = boardSize_;
	}
	std::ostringstream out;
	out << "FORBID ";
	if (isStarted && engine_.rule() == Rule::Renju && (snapshot.size() % 2 == 0)) {
		Position pos(bSize, false, Rule::Renju);
		for (Square m : snapshot)
			pos.make_move(m);
		for (int x = 0; x < bSize; ++x) {
			for (int y = 0; y < bSize; ++y) {
				const Square sq(x, y);
				if (pos[sq] == Empty && pos.isForbidden(sq))
					out << std::setfill('0') << std::setw(2) << x << std::setw(2) << y;
			}
		}
	}
	out << '.';
	emit(out.str());
}

void PiskvorkSession::handle_board_line(std::string_view trimmed) {
	if (to_upper_ascii(trimmed) == "DONE") {
		finalize_board();
		return;
	}
	if (boardHadError_)
		return;

	const size_t c1 = trimmed.find(',');
	if (c1 == std::string_view::npos) {
		boardHadError_ = true;
		return;
	}
	const size_t c2 = trimmed.find(',', c1 + 1);
	if (c2 == std::string_view::npos || trimmed.find(',', c2 + 1) != std::string_view::npos) {
		boardHadError_ = true;
		return;
	}
	auto x = parse_int<int>(trimmed.substr(0, c1));
	auto y = parse_int<int>(trimmed.substr(c1 + 1, c2 - c1 - 1));
	auto field = parse_int<int>(trimmed.substr(c2 + 1));
	if (!x || !y || !field || *x < 0 || *x >= boardSize_ || *y < 0 || *y >= boardSize_ ||
		(*field != 1 && *field != 2)) {
		boardHadError_ = true;
		return;
	}
	pendingBoard_.push_back({Square(*x, *y), *field});
}

void PiskvorkSession::finalize_board() {
	readingBoard_ = false;
	const bool doThink = boardThinkOnDone_;
	boardThinkOnDone_ = false;

	engine_.wait_for_search_finished();

	if (!started_) {
		pendingBoard_.clear();
		boardHadError_ = false;
		emit("ERROR Game not started");
		return;
	}
	if (boardHadError_) {
		pendingBoard_.clear();
		boardHadError_ = false;
		emit("ERROR Invalid BOARD entry");
		return;
	}

	// Build strictly alternating Black/White move sequence.
	// Piskvork convention: field 1 = engine's own stones, field 2 = opponent's stones.
	// In BOARD (doThink == true), it is always field 1 (engine)'s turn after DONE:
	//   - count(f1) == count(f2)     -> field 1 moved first (Black), field 2 is White.
	//   - count(f2) == count(f1) + 1 -> field 2 moved first (Black), field 1 is White.
	// In YXBOARD (doThink == false), arbitrary balanced positions (|f1 - f2| <= 1) are allowed.
	std::vector<Square> f1;
	std::vector<Square> f2;
	f1.reserve(pendingBoard_.size());
	f2.reserve(pendingBoard_.size());
	for (const auto& e : pendingBoard_) {
		if (e.field == 1)
			f1.push_back(e.sq);
		else
			f2.push_back(e.sq);
	}

	const bool balanced = doThink
							  ? (f1.size() == f2.size() || f2.size() == f1.size() + 1)
							  : (f1.size() == f2.size() || f1.size() == f2.size() + 1 || f2.size() == f1.size() + 1);
	if (!balanced) {
		pendingBoard_.clear();
		emit("ERROR Unbalanced BOARD stone counts");
		return;
	}

	int firstField = 1;
	if (f2.size() > f1.size())
		firstField = 2;
	else if (f1.size() > f2.size())
		firstField = 1;
	else if (!doThink && !pendingBoard_.empty())
		firstField = pendingBoard_.front().field;

	bool validAlternating = true;
	for (size_t i = 0; i < pendingBoard_.size(); ++i) {
		const int expected = (i % 2 == 0) ? firstField : (3 - firstField);
		if (pendingBoard_[i].field != expected) {
			validAlternating = false;
			break;
		}
	}

	std::vector<Square> ordered;
	ordered.reserve(pendingBoard_.size());
	if (validAlternating) {
		for (const auto& e : pendingBoard_)
			ordered.push_back(e.sq);
	} else {
		const auto& first = (firstField == 2) ? f2 : f1;
		const auto& second = (firstField == 2) ? f1 : f2;
		for (size_t i = 0; i < first.size(); ++i) {
			ordered.push_back(first[i]);
			if (i < second.size())
				ordered.push_back(second[i]);
		}
	}
	pendingBoard_.clear();

	// Reject duplicate squares
	for (size_t i = 0; i < ordered.size(); ++i) {
		for (size_t j = i + 1; j < ordered.size(); ++j) {
			if (ordered[i] == ordered[j]) {
				emit("ERROR Duplicate square in BOARD");
				return;
			}
		}
	}

	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		moves_ = std::move(ordered);
	}
	// An empty board always means a new game or a cleared board: wipe the transposition table
	// here as a safety net (even when the client did not send YXHASHCLEAR), so entries from
	// the previous game can never accumulate into the next one.
	if (moves_.empty()) {
		engine_.search_clear();
	}
	if (doThink)
		start_search_async();
}

void PiskvorkSession::meter_apply_weights(bool classic) {
	// No-op when the evaluator mode is already active (avoids a second NNUE weight load on every process boot).
	if (classic == explicitClassical_ && (!started_ || classic || Nnue::enabled())) {
		emit("MESSAGE Evaluator is already " + std::string(classic ? "classic." : "nnue."));
		return;
	}
	engine_.stop();
	engine_.wait_for_search_finished();
	if (classic) {
		config_.nnueFile = "<internal>";
		config_.nnueBlackFile.clear();
		config_.nnueWhiteFile.clear();
		explicitClassical_ = true;
	} else {
		// Clear explicit overrides so per-rule weights are auto-discovered in exeDir / cwd:
		// freestyle -> mix9svqfreestyle_bsmix.bin.lz4, standard -> mix9svqstandard_bs15.bin.lz4,
		// renju -> mix9svqrenju_bs15_black/white.bin.lz4 pair.
		config_.nnueFile.clear();
		config_.nnueBlackFile.clear();
		config_.nnueWhiteFile.clear();
		explicitClassical_ = false;
	}
	nnueAttemptedForRule_ = false;
	std::string err;
	if (started_) {
		if (!ensure_nnue_loaded(true, err))
			emit("MESSAGE Weight switch failed: " + err);
		else
			emit("MESSAGE Evaluator set to " + std::string(classic ? "classic" : "nnue") + ".");
	}
}

std::vector<Square> PiskvorkSession::compute_cand_filter(int candRange) const {
	std::vector<Square> out;
	std::vector<Square> snap;
	{
		std::lock_guard<std::mutex> lock(const_cast<std::mutex&>(stateMutex_));
		snap = moves_;
	}
	if (snap.empty()) return out;
	auto occ = [&](int x, int y) {
		for (Square s : snap) if (s.x() == x && s.y() == y) return true;
		return false;
	};
	auto near = [&](int x, int y, int r) {
		for (Square s : snap) if (std::abs(s.x() - x) <= r && std::abs(s.y() - y) <= r) return true;
		return false;
	};
	auto lineNear3 = [&](int x, int y) {
		for (Square s : snap) {
			const int dx = std::abs(s.x() - x), dy = std::abs(s.y() - y);
			const int m = std::max(dx, dy);
			if (m <= 3 && (dx == 0 || dy == 0 || dx == dy)) return true;
		}
		return false;
	};
	auto lineNear4 = [&](int x, int y) {
		for (Square s : snap) {
			const int dx = std::abs(s.x() - x), dy = std::abs(s.y() - y);
			if (std::max(dx, dy) <= 4 && (dx == 0 || dy == 0 || dx == dy)) return true;
		}
		return false;
	};
	auto threatSquare = [&](int x, int y) {
		// Include squares that complete or block a >=4-in-a-row line for either color
		const int dirs[4][2] = {{1,0},{0,1},{1,1},{1,-1}};
		for (int d = 0; d < 4; ++d) {
			for (int colorPass = 0; colorPass < 2; ++colorPass) {
				// place temporary stone conceptually: count existing neighbors in both directions
				int cnt = 1;
				for (int sgn = -1; sgn <= 1; sgn += 2) {
					for (int k = 1; k <= 4; ++k) {
						const int nx = x + sgn * k * dirs[d][0], ny = y + sgn * k * dirs[d][1];
						if (nx < 0 || nx >= 15 || ny < 0 || ny >= 15) break;
						bool found = false;
						for (size_t mi = colorPass; mi < snap.size(); mi += 2) {
							if (snap[mi].x() == nx && snap[mi].y() == ny) { found = true; break; }
						}
						if (!found) break;
						++cnt;
					}
				}
				if (cnt >= 4) return true;
			}
		}
		return false;
	};
	for (int y = 0; y < 15; ++y) {
		for (int x = 0; x < 15; ++x) {
			if (occ(x, y)) continue;
			bool inRange = false;
			switch (candRange) {
				case 0: inRange = near(x, y, 2); break;
				case 1: inRange = near(x, y, 2) || lineNear3(x, y); break;
				case 2: inRange = near(x, y, 3); break;
				case 3: inRange = near(x, y, 3) || lineNear4(x, y); break;
				case 4: inRange = near(x, y, 5); break;
				default: inRange = true; break;
			}
			if (inRange || threatSquare(x, y)) out.push_back(Square(x, y));
		}
	}
	return out;
}

void PiskvorkSession::apply_pending_resources() {
	if (pendingThreads_ > 0) {
		const size_t th = static_cast<size_t>(std::clamp(pendingThreads_, 1, static_cast<int>(limits_.maxThreads)));
		engine_.set_options("Threads", th);
		pendingThreads_ = 0;
	}
	if (pendingMemDirty_) {
		if (memoryConfigured_)
			apply_memory_limit();
		pendingMemDirty_ = false;
	}
}

void PiskvorkSession::start_meter_search(int multiPV, bool scanMode, bool advanceBoard, int balanceMode) {
	++vctGen_;
	vctCancel_.store(true, std::memory_order_relaxed);
	engine_.stop();
	engine_.wait_for_search_finished();
	if (vctThread_.joinable()) vctThread_.join();
	vctCancel_.store(false, std::memory_order_relaxed);

	std::string nnueErr;
	if (!ensure_nnue_loaded(false, nnueErr)) {
		emit("ERROR " + nnueErr);
		return;
	}
	apply_pending_resources();
	if (!memoryConfigured_) {
		apply_memory_limit();
		memoryConfigured_ = true;
	}

	int64_t turnMs = 0, incMs = 0, effTimeLeft = UNLIMITED_TIME_LEFT;
	bool turnSet = false, hasMatchClock = false;
	size_t nodeLim = 0;
	int depthLim = 0, bSize = boardSize_;
	std::vector<Square> snapshot;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		const bool matchLimited = !timeoutMatchSet_ || timeoutMatchMs_ > 0;
		effTimeLeft = timeLeftSet_ ? timeLeftMs_
								  : (timeoutMatchSet_ && timeoutMatchMs_ > 0 ? timeoutMatchMs_ : UNLIMITED_TIME_LEFT);
		hasMatchClock = matchLimited && effTimeLeft < UNLIMITED_TIME_LEFT;
		turnMs = timeoutTurnMs_;
		turnSet = timeoutTurnSet_;
		incMs = std::max<int64_t>(0, timeIncrementMs_);
		nodeLim = maxNodes_;
		depthLim = maxDepth_;
		snapshot = moves_;
		bSize = boardSize_;
	}

	// Unbounded live analysis: TIMEOUT_MATCH 0 + TIMEOUT_TURN 0 explicitly set, or streaming scan with no clock.
	const bool unbounded = (!hasMatchClock && ((turnSet && turnMs == 0) || (scanMode && turnMs <= 0)));
	// Accuracy-first deep analysis (review batches / Exact profile): drop the match clock so the
	// requested budget becomes a pure movetime limit, and let the engine use all of it without
	// the match-play proven-win early exit. Balance keeps its official fixed behaviour.
	const bool deepA = deepAnalysis_ && !unbounded && balanceMode == 0;
	// Long-range vision for strong evaluation (live analysis, scans, multi-point analysis and
	// deep review): widens candidates to Box4 U Line5 around every stone so distant advantage
	// points beyond the native two-cell compact range are evaluated. Timed single-PV play and
	// balance inspections keep the native candidate geometry untouched.
	const bool wideVision = (balanceMode == 0) && (unbounded || deepA || multiPV > 1);

	if (hasMatchClock && !unbounded && !deepA) {
		const size_t clk = static_cast<size_t>(std::max<int64_t>(1, effTimeLeft));
		engine_.set_options("clock_p1", clk);
		engine_.set_options("clock_p2", clk);
		engine_.set_options("inc_p1", static_cast<size_t>(incMs));
		engine_.set_options("inc_p2", static_cast<size_t>(incMs));
		if (turnSet && turnMs > 0 && turnMs < effTimeLeft)
			engine_.set_options("timeout_turn", static_cast<size_t>(turnMs));
		else
			engine_.set_options("timeout_turn", 0);
	} else {
		engine_.set_options("clock_p1", 0);
		engine_.set_options("clock_p2", 0);
		engine_.set_options("inc_p1", 0);
		engine_.set_options("inc_p2", 0);
		if (unbounded) engine_.set_options("timeout_turn", 0);
		else if (turnSet && turnMs > 0) engine_.set_options("timeout_turn", static_cast<size_t>(turnMs));
		else if (nodeLim == 0 && depthLim == 0) engine_.set_options("timeout_turn", 1000);
		else engine_.set_options("timeout_turn", 0);
	}
	engine_.set_options("nodes_limit", nodeLim);
	engine_.set_options("depth_limit", static_cast<size_t>(depthLim > 0 ? std::min(depthLim, MAX_DEPTH_HALF) : 0));
	engine_.set_options("swap1", 0);
	engine_.set_options("swapable", static_cast<size_t>(meterSwapable_));

	Position pos(bSize, !Nnue::enabled(), engine_.rule());
	for (Square sq : snapshot) pos.make_move(sq);
	const std::vector<Square> legalRoots = genRootMove(pos, wideVision);

	// Candidate range (INFO CAUTION_FACTOR) always follows the host setting:
	//   0..2 narrow the native root set; 3 is equivalent to the native Square3+Line4 box
	//   (kept native so forced-win shortcuts stay intact); 4 and 5 (Widest = full board)
	//   must be able to ADD legal empty points outside genRootMove()'s local box, otherwise
	//   far-away winning/kill points (e.g. a distant VCF/VCT kill) would be invisible.
	std::vector<Square> rootFilter;
	if (meterCandRange_ != 3)
		rootFilter = compute_cand_filter(meterCandRange_);
	const bool extendRoots = (meterCandRange_ >= 4);

	// Count effective roots; wide ranges are a union (native roots + legal filter points).
	size_t effRootCount = legalRoots.size();
	if (!rootFilter.empty()) {
		if (extendRoots) {
			for (const Square& sq : rootFilter) {
				if (pos.isLegalEmpty(sq) &&
					std::find(legalRoots.begin(), legalRoots.end(), sq) == legalRoots.end())
					++effRootCount;
			}
		} else {
			effRootCount = 0;
			for (const Square& sq : rootFilter) {
				if (std::find(legalRoots.begin(), legalRoots.end(), sq) != legalRoots.end())
					++effRootCount;
			}
			if (effRootCount == 0) { rootFilter.clear(); effRootCount = legalRoots.size(); }
		}
	}
	// Defend scan must cover every candidate point of the chosen range (up to the 512-slot
	// protocol limit / the 225-cell board), not a fixed 96-point slice.
	const int reqMp = balanceMode != 0 ? 1 : (scanMode ? 512 : (multiPV < 1 ? 1 : (multiPV > 64 ? 64 : multiPV)));
	const int actualMp = std::max(1, std::min<int>(reqMp, effRootCount > 0 ? static_cast<int>(effRootCount) : 1));

	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		meterScanMode_ = scanMode;
		meterAdvanceBoard_ = advanceBoard;
		meterBalanceMode_ = balanceMode;
		activeSearchHasMatchClock_ = hasMatchClock && !unbounded;
		activeSearchEffectiveTimeLeft_ = effTimeLeft;
		activeSearchTimeIncrement_ = incMs;
		activeSearchStartTime_ = std::chrono::steady_clock::now();
	}
	meterSlotCount_.store(actualMp, std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> outLk(meterOutMutex_);
		meterSlotLastMs_.fill(0);
		meterSlotLastDepth_.fill(-1);
		meterSlotShownScore_.fill(0);
		meterSlotShownValid_.fill(false);
		meterSlotShownDepth_.fill(-1);
		meterSlotShownInternalDepth_.fill(-1);
		meterSlotShownBest_.fill(-1);
		meterSlotPendingBest_.fill(-1);
	}
	suppressBestMove_.store(false, std::memory_order_release);
	engine_.set_options("MultiPV", static_cast<size_t>(actualMp));
	engine_.go(bSize, std::move(snapshot), static_cast<size_t>(actualMp), rootFilter, unbounded, extendRoots,
			   balanceMode, meterBalanceBias_, wideVision, deepA);
}

void PiskvorkSession::emit_meter_pv_block_raw(const InfoFull& info) {
	const int slot = static_cast<int>(info.multiPV) - 1;
	if (slot < 0 || slot >= 512) return;
	// Armor: publish only fully completed iterative-deepening layers. Aspiration
	// re-searches and aborted partial layers otherwise leak transient scores/PVs
	// and make the displayed evaluation jump wildly in live Meter analysis.
	if (!info.completedIteration)
		return;
	const int numPv = std::max(1, std::min(512, meterSlotCount_.load(std::memory_order_relaxed)));
	if (slot >= numPv) return;

	const int64_t nowMs = std::chrono::duration_cast<std::chrono::milliseconds>(
		std::chrono::steady_clock::now().time_since_epoch()).count();

	std::lock_guard<std::mutex> outLk(meterOutMutex_);
	// Anti-flood throttle per slot at high multiPV; always emit slot 0 promptly and never skip a slot's first sample.
	const int64_t minGap = (numPv > 32) ? (slot == 0 ? 12 : 45) : (numPv > 8 ? (slot == 0 ? 15 : 30) : 20);
	const int curHalfDepth = static_cast<int>(info.depth);
	const bool depthAdvanced = (meterSlotLastDepth_[slot] != curHalfDepth);
	if (!info.forcePublish && !depthAdvanced && minGap > 0 && meterSlotLastMs_[slot] != 0 &&
		nowMs - meterSlotLastMs_[slot] < minGap)
		return;
	meterSlotLastMs_[slot] = nowMs;
	meterSlotLastDepth_[slot] = curHalfDepth;

	// Momoku info.depth is in half-plies; Meter UI / Rapfi INFO DEPTH expects full plies.
	int depthPlies = std::max(1, static_cast<int>(std::lround(info.depth * 0.5)));
	const int internalDepth = static_cast<int>(info.depth);
	Value v = info.score;
	const bool mateScore = is_win(v) || is_loss(v);
	const bool primaryArmor = (meterBalanceMode_ == 0 && numPv == 1 && slot == 0);
	const int newBest = info.pv.empty() ? -1 : static_cast<int>(info.pv[0]._sq);
	// Armor: emit full-ply layers only. Interior half-ply iterations otherwise publish
	// duplicate displayed depths with different scores and make live analysis flicker.
	// Terminal overrides (mate/book/node-limit republish) bypass the layer filters.
	if (meterBalanceMode_ == 0 && !info.forcePublish) {
		if ((internalDepth & 1) != 0 || internalDepth < meterSlotShownInternalDepth_[slot])
			return;
		// Armor: a new best move must persist for one full layer before replacing the shown
		// PV, unless the evaluation moved decisively (>=120 cp) or mate was found. This
		// removes near-equal best-move flipping while keeping real tactics immediate.
		if (primaryArmor && !mateScore && newBest != -1 && meterSlotShownBest_[slot] != -1 &&
			newBest != meterSlotShownBest_[slot]) {
			const int prevScore = meterSlotShownValid_[slot] ? meterSlotShownScore_[slot] : static_cast<int>(v);
			if (std::abs(static_cast<int>(v) - prevScore) < 120 && meterSlotPendingBest_[slot] != newBest) {
				meterSlotPendingBest_[slot] = newBest;
				return;
			}
		}
	}
	if (meterBalanceMode_ == 0) {
		meterSlotShownDepth_[slot] = depthPlies;
		meterSlotShownInternalDepth_[slot] = internalDepth;
	}

	// Armor: smooth only the single-PV primary score across completed layers.
	// MultiPV, defense-scan and balance lines stay raw so ranking / targets remain exact.
	if (primaryArmor) {
		if (newBest != -1) {
			meterSlotShownBest_[slot] = newBest;
			meterSlotPendingBest_[slot] = -1;
		}
		if (mateScore || !meterSlotShownValid_[slot]) {
			meterSlotShownScore_[slot] = static_cast<int>(v);
			meterSlotShownValid_[slot] = true;
		} else {
			const int prev = meterSlotShownScore_[slot];
			const int raw = static_cast<int>(v);
			const int delta = raw - prev;
			if (delta != 0) {
				// Adaptive EMA: gentle damping on small depth jitter, faster catch-up on genuine jumps.
				const int absDelta = std::abs(delta);
				const double alpha = absDelta >= 400 ? 0.78 : (absDelta >= 160 ? 0.50 : 0.26);
				int next = prev + static_cast<int>(std::lround(alpha * static_cast<double>(delta)));
				if (next == prev)
					next = prev + (delta > 0 ? 1 : -1);
				v = static_cast<Value>(next);
				meterSlotShownScore_[slot] = next;
			} else {
				v = static_cast<Value>(prev);
			}
		}
	}
	const std::string evalStr = format_ev_value(v);
	double wr = 0.5;
	if (is_win(v)) wr = 1.0;
	else if (is_loss(v)) wr = 0.0;
	else wr = 1.0 / (1.0 + std::exp(-static_cast<double>(v) / 116.37));
	char wrBuf[32];
	std::snprintf(wrBuf, sizeof(wrBuf), "%.4f", wr);

	// On proven forced-mate roots Momoku's root loop can exhaust the depth ceiling in milliseconds without new nodes;
	// clamp the reported ply depth to a meaningful PV length instead of flashing an artificial 225.
	if (is_win(v) || is_loss(v))
		depthPlies = std::min(depthPlies, std::max(2, static_cast<int>(info.pv.size())));
	const int selPlies = std::max(depthPlies, info.selDepth);
	std::ostringstream out;
	out << "INFO PV " << slot << "\n";
	out << "INFO NUMPV " << numPv << "\n";
	out << "INFO DEPTH " << depthPlies << "\n";
	out << "INFO SELDEPTH " << selPlies << "\n";
	out << "INFO NODES " << info.nodes << "\n";
	out << "INFO TOTALNODES " << info.nodes << "\n";
	out << "INFO TOTALTIME " << info.timeMs << "\n";
	out << "INFO SPEED " << info.nps << "\n";
	out << "INFO EVAL " << evalStr << "\n";
	out << "INFO WINRATE " << wrBuf << "\n";
	out << "INFO BESTLINE";
	for (Square sq : info.pv)
		out << ' ' << sq.gomocupMove();
	out << "\nINFO PV DONE";
	emit(out.str());
}

void PiskvorkSession::emit_meter_pv_block(const InfoFull& info) {
	if (meterBalanceMode_ != 0) {
		emit_meter_balance_block(info);
		return;
	}
	emit_meter_pv_block_raw(info);
}

// Restored YXBALANCE* semantics (cf. Rapfi command/gomocup.cpp balance() +
// BalanceMoveValueComparator): the reported top PV is the candidate move whose
// searched value is closest to the target bias, instead of the highest-scoring move.
// All MultiPV slots are collected at the current deepest iterative-deepening layer;
// the closest-to-target slot is emitted as slot 0 (INFO BESTLINE).
void PiskvorkSession::emit_meter_balance_block(const InfoFull& info) {
	if (meterBalanceMode_ == 0) {
		emit_meter_pv_block_raw(info);
		return;
	}
	// The engine now runs a dedicated balance root (utility window |bias|-|v-bias|,
	// same as Rapfi): it emits one completed-layer result per depth, already the
	// closest-to-target move (ONE) or move/reply pair (TWO) with the root-perspective
	// evaluation of the resulting position.
	if (!info.completedIteration) return;
	InfoFull chosen = info;
	chosen.multiPV = 1;
	emit_meter_pv_block_raw(chosen);
}

void PiskvorkSession::start_vct_recon(bool foursOnly, int depthArg) {
	++vctGen_;
	vctCancel_.store(true, std::memory_order_relaxed);
	engine_.stop();
	engine_.wait_for_search_finished();
	if (vctThread_.joinable()) vctThread_.join();

	const uint64_t myGen = vctGen_.load(std::memory_order_relaxed);
	vctCancel_.store(false, std::memory_order_relaxed);

	std::vector<Square> snap;
	int bSize = boardSize_, attackerSide = vctAttacker_;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		snap = moves_;
		bSize = boardSize_;
	}
	Piece attacker = (attackerSide == 1) ? P1 : (attackerSide == 2) ? P2 : ((snap.size() % 2 == 0) ? P1 : P2);
	const int maxDepth = std::clamp(depthArg > 0 ? depthArg : vctReconDepth_, 1, 32);
	const int maxNodes = static_cast<int>(std::clamp<int64_t>(vctReconNodes_, 65536, 12000000));
	const int threeBranch = foursOnly ? 1 : (vctReconFours_ ? 4 : 12);

	// The VCT/VCF proof engine models Freestyle 15x15 (overlines win, no forbidden moves).
	// Never emit a "proven" VCT win under Standard or Renju rules.
	if (engine_.rule() != Rule::Freestyle) {
		vctCancel_.store(false, std::memory_order_relaxed);
		emit("MESSAGE VCT/VCF threat-space solver only applies to Freestyle rule (RULE 0); no kill line claimed");
		std::ostringstream noneMsg;
		noneMsg << "YXVCTNONE " << maxDepth << " 0";
		emit(noneMsg.str());
		return;
	}

	vctThread_ = std::thread([this, snap, bSize, attacker, maxDepth, maxNodes, threeBranch, myGen]() {
		Position pos(bSize, false, engine_.rule());
		for (Square s : snap) pos.make_move(s);
		vct::Solver solver;
		solver.set_cancel_flag(&vctCancel_);
		if (vctTimeMs_ > 0) solver.set_time_budget_ms(vctTimeMs_);
		const auto res = solver.solve(pos, attacker, maxDepth, maxNodes, threeBranch);
		if (myGen != vctGen_.load(std::memory_order_relaxed)) return;
		std::ostringstream out;
		if (res.win && res.move != Square::NONE && !vctCancel_.load(std::memory_order_relaxed)) {
			out << "YXVCTLINE " << maxDepth << ' ' << res.move.gomocupMove();
			// Emit full principal variation (skipping index 0 which equals res.move) so the host
			// reports the real mate length and UI displays accurate N-ply winning lines.
			if (res.pv.size() >= 2)
				for (size_t k = 1; k < res.pv.size(); ++k) out << ' ' << res.pv[k].gomocupMove();
		} else {
			out << "YXVCTNONE " << maxDepth << ' ' << ((res.hitCap || vctCancel_.load(std::memory_order_relaxed)) ? 1 : 0);
		}
		emit(out.str());
	});
}

void PiskvorkSession::start_search_async() {
	engine_.wait_for_search_finished();
	meterScanMode_ = false;
	meterAdvanceBoard_ = true;
	meterBalanceMode_ = 0;
	meterSlotCount_.store(1, std::memory_order_relaxed);
	{
		std::lock_guard<std::mutex> outLk(meterOutMutex_);
		meterSlotLastMs_.fill(0);
		meterSlotLastDepth_.fill(-1);
		meterSlotShownScore_.fill(0);
		meterSlotShownValid_.fill(false);
		meterSlotShownDepth_.fill(-1);
		meterSlotShownInternalDepth_.fill(-1);
		meterSlotShownBest_.fill(-1);
		meterSlotPendingBest_.fill(-1);
	}
	std::string nnueErr;
	if (!ensure_nnue_loaded(/*forceReload=*/false, nnueErr)) {
		emit("ERROR " + nnueErr);
		return;
	}
	apply_pending_resources();
	if (!memoryConfigured_) {
		apply_memory_limit();
		memoryConfigured_ = true;
	}

	int64_t effectiveTimeLeft = UNLIMITED_TIME_LEFT;
	bool hasMatchClock = false;
	int64_t turnMs = 0;
	bool turnSet = false;
	int64_t incMs = 0;
	size_t nodeLim = 0;
	int depthLim = 0;
	std::vector<Square> snapshot;
	int bSize = RULE_BOARD_SIZE;
	{
		std::lock_guard<std::mutex> lock(stateMutex_);
		const bool matchLimited = !timeoutMatchSet_ || timeoutMatchMs_ > 0;
		effectiveTimeLeft = timeLeftSet_
								? timeLeftMs_
								: (timeoutMatchSet_ && timeoutMatchMs_ > 0 ? timeoutMatchMs_ : UNLIMITED_TIME_LEFT);
		hasMatchClock = matchLimited && effectiveTimeLeft < UNLIMITED_TIME_LEFT;
		turnMs = timeoutTurnMs_;
		turnSet = timeoutTurnSet_;
		incMs = std::max<int64_t>(0, timeIncrementMs_);
		nodeLim = maxNodes_;
		depthLim = maxDepth_;
		activeSearchHasMatchClock_ = hasMatchClock;
		activeSearchEffectiveTimeLeft_ = effectiveTimeLeft;
		activeSearchTimeIncrement_ = incMs;
		activeSearchStartTime_ = std::chrono::steady_clock::now();
		snapshot = moves_;
		bSize = boardSize_;
	}

	if (hasMatchClock) {
		const size_t clk = static_cast<size_t>(std::max<int64_t>(1, effectiveTimeLeft));
		const size_t inc = static_cast<size_t>(incMs);
		engine_.set_options("clock_p1", clk);
		engine_.set_options("clock_p2", clk);
		engine_.set_options("inc_p1", inc);
		engine_.set_options("inc_p2", inc);
		// If timeout_turn is a tighter per-move cap than remaining match time, enforce both;
		// otherwise keep timeout_turn=0 so full game-clock mode (singleForcedMove, singularRootStop) applies.
		if (turnSet && turnMs > 0 && turnMs < effectiveTimeLeft)
			engine_.set_options("timeout_turn", static_cast<size_t>(turnMs));
		else
			engine_.set_options("timeout_turn", 0);
	} else {
		engine_.set_options("clock_p1", 0);
		engine_.set_options("clock_p2", 0);
		engine_.set_options("inc_p1", 0);
		engine_.set_options("inc_p2", 0);
		if (turnSet && turnMs > 0) {
			engine_.set_options("timeout_turn", static_cast<size_t>(turnMs));
		} else if (turnSet && turnMs == 0 && nodeLim == 0 && depthLim == 0) {
			// Piskvork: timeout_turn=0 without match/node/depth limits means "play as fast as possible".
			engine_.set_options("timeout_turn", 50);
		} else if (nodeLim == 0 && depthLim == 0) {
			engine_.set_options("timeout_turn", static_cast<size_t>(std::max<int64_t>(100, turnMs)));
		} else {
			engine_.set_options("timeout_turn", 0);
		}
	}

	engine_.set_options("nodes_limit", nodeLim);
	engine_.set_options("depth_limit", static_cast<size_t>(depthLim));
	engine_.set_options("MultiPV", 1);
	engine_.set_options("swap1", 0);
	engine_.set_options("swapable", 0);

	// Meter host play path: BOARD/TURN (incremental play) must honour the same
	// Candidate Range setting as the YX analysis commands. Non-meter Gomocup play
	// keeps the stock native candidates so tournament behaviour is untouched.
	std::vector<Square> rootFilter;
	if (meterProto_ && meterCandRange_ != 3)
		rootFilter = compute_cand_filter(meterCandRange_);
	const bool extendRoots = meterProto_ && (meterCandRange_ >= 4);

	suppressBestMove_.store(false, std::memory_order_release);
	engine_.go(bSize, std::move(snapshot), 0, rootFilter, false, extendRoots);
}

bool PiskvorkSession::handle_line(std::string_view rawLine) {
	const std::string_view trimmed = trim_sv(rawLine);
	if (trimmed.empty())
		return true;

	if (readingBoard_) {
		handle_board_line(trimmed);
		return true;
	}

	size_t sp = 0;
	while (sp < trimmed.size() && !std::isspace(static_cast<unsigned char>(trimmed[sp])))
		++sp;
	const std::string cmd = to_upper_ascii(trimmed.substr(0, sp));
	const std::string_view rest = trim_sv(trimmed.substr(sp));

	if (cmd == "END") {
		++vctGen_;
		vctCancel_.store(true, std::memory_order_relaxed);
		if (vctThread_.joinable()) vctThread_.join();
		cancel_active_search();
		return false;
	}
	if (cmd == "YXSTOP" || cmd == "STOP") {
		if (vctThread_.joinable()) vctCancel_.store(true, std::memory_order_relaxed);
		// Interrupt any running search immediately without blocking the protocol thread;
		// the search worker will emit its best move via on_bestmove.
		engine_.stop();
		return true;
	}
	if (cmd == "ABOUT") {
		if (meterProto_) {
			// Meter host sets ready on the exact prefix `name="Rapfi"`; keep upstream attribution after it.
			emit("name=\"Rapfi\", version=\"" METER_ENGINE_VERSION "\", author=\"Meter Gomoku engine contributors (Rapfi GPL-3.0)\"");
		} else {
			emit("name=\"MeterEngine\", version=\"" METER_ENGINE_VERSION
				 "\", author=\"Meter Gomoku engine contributors\", country=\"CN\"");
		}
		return true;
	}
	if (cmd == "START") {
		const auto tokens = split_ws(rest);
		if (tokens.size() == 1) {
			auto sz = parse_int<int>(tokens[0]);
			handle_start(sz ? *sz : -1, sz ? *sz : -1);
		} else if (tokens.size() == 2) {
			auto w = parse_int<int>(tokens[0]);
			auto h = parse_int<int>(tokens[1]);
			handle_start(w ? *w : -1, h ? *h : -1);
		} else {
			handle_start(-1, -1);
		}
		return true;
	}
	if (cmd == "RECTSTART") {
		const size_t comma = rest.find(',');
		if (comma != std::string_view::npos) {
			auto w = parse_int<int>(rest.substr(0, comma));
			auto h = parse_int<int>(rest.substr(comma + 1));
			if (w && h && *w == RULE_BOARD_SIZE && *h == RULE_BOARD_SIZE) {
				handle_start(*w, *h);
				return true;
			}
		}
		emit("ERROR Rectangular board is not supported");
		return true;
	}
	if (cmd == "RESTART") {
		handle_restart();
		return true;
	}
	if (cmd == "BEGIN") {
		handle_begin();
		return true;
	}
	if (cmd == "TURN") {
		handle_turn(rest);
		return true;
	}
	if (cmd == "TAKEBACK") {
		handle_takeback(rest);
		return true;
	}
	if (cmd == "BOARD" || cmd == "YXBOARD") {
		engine_.stop();
		engine_.wait_for_search_finished();
		readingBoard_ = true;
		boardThinkOnDone_ = (cmd == "BOARD");
		boardHadError_ = false;
		pendingBoard_.clear();
		// Support both native multiline board (entries on following lines) and Meter host's
		// single-line inline board: "YXBOARD x1,y1,f1 x2,y2,f2 ... DONE".
		if (!rest.empty()) {
			std::istringstream iss{std::string(rest)};
			std::string tok;
			while (iss >> tok) {
				// Strip trailing commas if any
				while (!tok.empty() && tok.back() == ',') tok.pop_back();
				if (tok.empty()) continue;
				handle_board_line(tok);
				if (!readingBoard_) break; // DONE consumed
			}
		}
		return true;
	}
	if (cmd == "YXNBEST") {
		int n = 1;
		if (auto v = parse_int<int>(rest)) n = std::clamp(*v, 1, 64);
		start_meter_search(n, false, false, 0);
		return true;
	}
	if (cmd == "YXSEARCHDEFEND") {
		start_meter_search(96, true, false, 0);
		return true;
	}
	if (cmd == "YXBALANCEONE" || cmd == "YXBALANCETWO") {
		const bool one = (cmd == "YXBALANCEONE");
		int bias = 0;
		if (auto v = parse_int<int>(rest)) bias = *v;
		// Both modes target the same root-perspective value: ONE wants the move whose
		// resulting value is closest to bias; TWO's pair (move, reply) has exactly that
		// move value after the reply, so the same selection yields the balanced pair.
		meterBalanceBias_ = bias;
		{
			std::lock_guard<std::mutex> lk(meterBalanceMutex_);
			for (auto& sl : meterBalanceSlots_) sl = MeterBalanceSlot{};
			meterBalanceCollectDepth_ = -1;
			meterBalanceCollectCount_ = 0;
			meterBalanceEmittedDepth_ = -1;
		}
		// Balance must consider the whole candidate range, not a fixed top slice:
		// 16/24-line MultiPV often contains only winning moves far from the target.
		start_meter_search(512, false, false, one ? 1 : 2);
		return true;
	}
	if (cmd == "YXTURN") {
		// YXTURN x,y <pv> : advance board by one stone, run analysis with MultiPV=pv (pv=0 -> scan)
		const size_t comma = rest.find(',');
		if (comma != std::string_view::npos) {
			const size_t sp2 = rest.find_first_of(" \t", comma);
			auto xv = parse_int<int>(rest.substr(0, comma));
			auto yv = parse_int<int>(rest.substr(comma + 1, (sp2 == std::string_view::npos ? rest.size() : sp2) - comma - 1));
			int pv = 1;
			if (sp2 != std::string_view::npos) {
				if (auto nv = parse_int<int>(rest.substr(sp2 + 1))) pv = std::max(0, *nv);
			}
			if (xv && yv && *xv >= 0 && *xv < boardSize_ && *yv >= 0 && *yv < boardSize_) {
				{
					std::lock_guard<std::mutex> lock(stateMutex_);
					Square s(*xv, *yv);
					if (!is_occupied(moves_, s)) moves_.push_back(s);
				}
				if (pv <= 0) start_meter_search(96, true, false, 0);
				else start_meter_search(pv, false, false, 0);
			} else {
				emit("ERROR Invalid YXTURN coordinates");
			}
			return true;
		}
		emit("ERROR Invalid YXTURN");
		return true;
	}
	if (cmd == "YXVCT" || cmd == "YXVCF") {
		int d = 0;
		if (auto v = parse_int<int>(rest)) d = std::clamp(*v, 1, 32);
		start_vct_recon(cmd == "YXVCF", d);
		return true;
	}
	if (cmd == "RELOADCONFIG") {
		const std::string u = to_upper_ascii(rest);
		meter_apply_weights(u.find("CLASSIC") != std::string::npos);
		return true;
	}
	if (cmd == "INFO") {
		handle_info(rest);
		return true;
	}
	if (cmd == "YXHASHCLEAR") {
		engine_.stop();
		engine_.wait_for_search_finished();
		engine_.search_clear();
		emit("MESSAGE Transposition table cleared.");
		return true;
	}
	if (cmd == "YXSHOWHASHUSAGE") {
		emit("MESSAGE Transposition table size: " + std::to_string(engine_.hash_size_mb()) + " MB");
		return true;
	}
	if (cmd == "YXSHOWFORBID") {
		engine_.wait_for_search_finished();
		handle_show_forbid();
		return true;
	}

	emit("UNKNOWN Unsupported command: " + std::string(trimmed));
	return true;
}
