#pragma once

#include "Database.h"
#include "PluginGuards.h"

#include <condition_variable>
#include <deque>
#include <functional>
#include <mutex>
#include <stop_token>
#include <thread>
#include <utility>
#include <vector>

namespace ShopDb
{
	// Jobs are posted by the game thread. Destruction drains them in order before joining.
	class DbWorker
	{
	public:
		using Job = std::function<void(Db&)>;

		explicit DbWorker(DbConfig config)
			: thread_(PluginGuards::StartThread("ArkShopUI database worker",
				[this, config = std::move(config)](std::stop_token stop) mutable
				{
					Run(stop, std::move(config));
				}))
		{
		}

		void Post(Job job)
		{
			{
				std::lock_guard lock(mutex_);
				jobs_.push_back(std::move(job));
			}
			wake_.notify_one();
		}

	private:
		void Run(std::stop_token stop, DbConfig config)
		{
			const PluginGuards::MysqlThreadScope mysql_thread;
			Db db(std::move(config));
			for (;;)
			{
				Job job;
				{
					std::unique_lock lock(mutex_);
					if (!wake_.wait(lock, stop, [this] { return !jobs_.empty(); }))
						return;
					job = std::move(jobs_.front());
					jobs_.pop_front();
				}
				PluginGuards::Guarded("ArkShopUI database job", [&] { job(db); }, [] {});
			}
		}

		std::mutex mutex_;
		std::condition_variable_any wake_;
		std::deque<Job> jobs_;
		std::jthread thread_; // Joined before destroying the queue, condition variable, or mutex.
	};

	// Results going back to the game thread. Drained by a game-thread timer.
	class GameQueue
	{
	public:
		void Post(std::function<void()> fn)
		{
			std::lock_guard lock(mutex_);
			items_.push_back(std::move(fn));
		}

		void Drain()
		{
			std::vector<std::function<void()>> local;
			{
				std::lock_guard lock(mutex_);
				local.swap(items_);
			}
			for (auto& fn : local)
				PluginGuards::Guarded("ArkShopUI database reply", fn, [] {});
		}

		void Clear()
		{
			std::lock_guard lock(mutex_);
			items_.clear();
		}

	private:
		std::mutex mutex_;
		std::vector<std::function<void()>> items_;
	};
}
