// A type's signal state per channel, kept in its instance and viewed by its codes
// (docs/writing-a-node-type.md#state-across-a-change-and-a-start): a code a change or a reshape swaps in carries on
// from the last sample the old one wrote, no block is freed while a code views it, and a start begins from rest.
// Header-only. Everything but a view's reads runs on the main loop alone (configure, the change version, a code's
// prepare and release, and a code's destruction), so the counts are never raced; the realtime thread only reads and
// writes the blocks through the view of the code it runs.
#pragma once
#include <concepts>
#include <cstddef>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

namespace ear::dsp {

/// A block brought to rest by `reset()`: a filter's or an envelope's state at 0, a line's samples zeros. It keeps what
/// it allocated.
template <class T>
concept Restable = requires(T& block) {
	{ block.reset() } noexcept;
};

/// One block of T per channel. The instance's current set and every code's view own each block jointly: it is freed
/// when the last of them lets go, which only the main loop does. A change version's new set is kept aside as pending
/// with the channel count it was made for, and the next change version's `old` count tells whether that change
/// committed (its set becomes current) or ended uncommitted (its set is dropped, and its new blocks go with its code).
template <Restable T> class ChannelStates {
	/// How many codes viewing this set are prepared and not yet released: a prepare that finds none is a start.
	struct Prepared {
		std::size_t codes = 0;
	};

public:
	/// What a code holds: the blocks of its channels, from 0. Move-only, so a code that holds one is too.
	class View {
	public:
		View(View&& other) noexcept
			: prepared_(std::move(other.prepared_)), blocks_(std::move(other.blocks_)),
			  isPrepared_(std::exchange(other.isPrepared_, false)) {}
		View& operator=(View&& other) noexcept {
			if (this != &other) {
				release();
				prepared_ = std::move(other.prepared_);
				blocks_ = std::move(other.blocks_);
				isPrepared_ = std::exchange(other.isPrepared_, false);
			}
			return *this;
		}
		View(const View&) = delete;
		View& operator=(const View&) = delete;
		/// A code destroyed prepared (a type's bug, or a framework that never released it) still lowers the count.
		~View() { release(); }

		std::size_t size() const noexcept { return blocks_.size(); }
		/// Channel c's block (c below size()); on the realtime thread, the one place it is read and written.
		T& operator[](std::size_t c) const noexcept { return *blocks_[c]; }

		/// The code's prepare: with no other code of the set prepared it is a start (the first, or one after a stop's
		/// silence released the code, or of a code a change made while stopped), and every block it views is reset to
		/// rest; with one prepared it is a change while the old code plays, and the blocks are left as they are. A
		/// second prepare without a release counts once.
		void prepare() noexcept {
			if (isPrepared_ || !prepared_) return;
			if (prepared_->codes == 0)
				for (const std::shared_ptr<T>& block : blocks_) block->reset();
			++prepared_->codes;
			isPrepared_ = true;
		}
		/// The code's release. Without a prepare it does nothing.
		void release() noexcept {
			if (!std::exchange(isPrepared_, false) || !prepared_) return;
			--prepared_->codes;
		}

	private:
		friend class ChannelStates;
		View(std::shared_ptr<Prepared> prepared, std::vector<std::shared_ptr<T>> blocks) noexcept
			: prepared_(std::move(prepared)), blocks_(std::move(blocks)) {}

		std::shared_ptr<Prepared> prepared_;
		std::vector<std::shared_ptr<T>> blocks_;
		bool isPrepared_ = false;
	};

	/// configure's: the current set, `count` blocks, block c made by `make(c)` (a T), and the view of its code.
	template <class Make>
		requires std::convertible_to<std::invoke_result_t<Make&, std::size_t>, T>
	View create(std::size_t count, Make make) {
		pending_.reset();
		current_.clear();
		current_.reserve(count);
		for (std::size_t c = 0; c < count; ++c) current_.push_back(std::make_shared<T>(make(c)));
		return View(prepared_, current_);
	}

	/// The change version's, for a code it answers with: the set for `now` channels, from the settings the
	/// configuration applies (`old`, its channel count). First the last change's pending set is judged: made for `old`
	/// channels, that change committed and its set becomes current; otherwise it is dropped, the current set
	/// untouched. Then the new set keeps the current blocks of the channels that stay and makes the added ones by
	/// `make(c)`, and is kept aside as pending, the current set unchanged until the next change version learns the
	/// commit. A removed channel's block lives on while the old code or the current set holds it.
	template <class Make>
		requires std::convertible_to<std::invoke_result_t<Make&, std::size_t>, T>
	View change(std::size_t old, std::size_t now, Make make) {
		if (pending_) {
			if (pending_->count == old) promote();
			pending_.reset();
		}
		std::vector<std::shared_ptr<T>> next;
		next.reserve(now);
		for (std::size_t c = 0; c < now; ++c)
			next.push_back(c < current_.size() ? current_[c] : std::make_shared<T>(make(c)));
		Pending pending{.count = now, .blocks = {}};
		pending.blocks.reserve(now);
		for (const std::shared_ptr<T>& block : next) pending.blocks.push_back(block);
		pending_ = std::move(pending);
		return View(prepared_, std::move(next));
	}

	/// How many channels the current set has.
	std::size_t size() const noexcept { return current_.size(); }

private:
	/// The pending set's blocks become current, if every one is still viewed (by the code that committed): a pending set
	/// whose code was never kept (the change version answered without it) is dropped instead.
	void promote() {
		std::vector<std::shared_ptr<T>> blocks;
		blocks.reserve(pending_->blocks.size());
		for (const std::weak_ptr<T>& block : pending_->blocks) {
			std::shared_ptr<T> held = block.lock();
			if (!held) return;
			blocks.push_back(std::move(held));
		}
		current_ = std::move(blocks);
	}

	struct Pending {
		std::size_t count;
		std::vector<std::weak_ptr<T>> blocks; // its code's: the set does not keep them alive
	};

	std::shared_ptr<Prepared> prepared_ = std::make_shared<Prepared>();
	std::vector<std::shared_ptr<T>> current_;
	std::optional<Pending> pending_;
};

} // namespace ear::dsp
