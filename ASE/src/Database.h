#pragma once
// Thin MariaDB Connector/C wrapper plus a single background worker thread.
// Every query in the plugin runs on the worker; the game thread only queues jobs.

#include <mysql/mysql.h> // vcpkg libmariadb installs headers under include/mysql

#include <condition_variable>
#include <cstring>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

namespace ShopDb
{
	struct DbConfig
	{
		std::string host = "127.0.0.1";
		unsigned int port = 3306;
		std::string user;
		std::string password;
		std::string database;
		bool ssl = false; // false: plain connection (local / LAN MariaDB without TLS)
	};

	using DbRow = std::vector<std::optional<std::string>>;

	class Db
	{
	public:
		explicit Db(DbConfig cfg) : cfg_(std::move(cfg)) {}
		~Db() { Close(); }

		Db(const Db&) = delete;
		Db& operator=(const Db&) = delete;

		const std::string& LastError() const { return last_error_; }

		bool Connect()
		{
			Close();
			conn_ = mysql_init(nullptr);
			if (!conn_)
			{
				last_error_ = "mysql_init failed";
				return false;
			}

			unsigned int timeout = 5;
			mysql_options(conn_, MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
			mysql_options(conn_, MYSQL_OPT_READ_TIMEOUT, &timeout);
			mysql_options(conn_, MYSQL_OPT_WRITE_TIMEOUT, &timeout);
			mysql_options(conn_, MYSQL_SET_CHARSET_NAME, "utf8mb4");

			// Connector/C 3.4+ requires TLS and verifies the server certificate by default, which fails
			// against a MariaDB server without TLS ("SSL is required, but the server does not support it").
			// Ssl=false: never use TLS. Ssl=true: require TLS but accept a self-signed server certificate.
			my_bool enforce = cfg_.ssl ? 1 : 0;
			my_bool verify = 0;
			mysql_optionsv(conn_, MYSQL_OPT_SSL_ENFORCE, &enforce);
			mysql_optionsv(conn_, MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &verify);

			if (!mysql_real_connect(conn_, cfg_.host.c_str(), cfg_.user.c_str(), cfg_.password.c_str(),
				cfg_.database.c_str(), cfg_.port, nullptr, 0))
			{
				last_error_ = mysql_error(conn_);
				Close();
				return false;
			}
			// All formatted timestamps are UTC, on every (re)connect.
			const char* tz = "SET time_zone='+00:00'";
			mysql_real_query(conn_, tz, static_cast<unsigned long>(strlen(tz)));
			return true;
		}

		void Close()
		{
			if (conn_)
			{
				mysql_close(conn_);
				conn_ = nullptr;
			}
			in_transaction_ = false;
		}

		bool BeginTransaction()
		{
			if (in_transaction_ || Exec("START TRANSACTION") < 0) return false;
			in_transaction_ = true;
			return true;
		}

		bool CommitTransaction()
		{
			if (!in_transaction_) return false;
			const bool ok = Exec("COMMIT") >= 0;
			if (ok) in_transaction_ = false;
			return ok;
		}

		void RollbackTransaction()
		{
			if (in_transaction_) (void)Exec("ROLLBACK");
			in_transaction_ = false;
		}

		// Bound UTF-8 strings, including quotes/backslashes, are independent of the server's sql_mode.
		// Never replay an individual write after connection loss: its caller retries the whole snapshot.
		bool ExecParams(const std::string& sql, const std::vector<std::string>& values)
		{
			if (!conn_ && !Connect()) return false;
			MYSQL_STMT* statement = mysql_stmt_init(conn_);
			if (!statement) { last_error_ = mysql_error(conn_); return false; }
			bool ok = mysql_stmt_prepare(statement, sql.c_str(), static_cast<unsigned long>(sql.size())) == 0;
			std::vector<MYSQL_BIND> bindings(values.size());
			std::vector<unsigned long> lengths(values.size());
			if (ok && mysql_stmt_param_count(statement) != values.size())
			{
				last_error_ = "prepared statement parameter count mismatch";
				mysql_stmt_close(statement);
				return false;
			}
			for (std::size_t i = 0; i < values.size(); ++i)
			{
				lengths[i] = static_cast<unsigned long>(values[i].size());
				bindings[i].buffer_type = MYSQL_TYPE_STRING;
				bindings[i].buffer = const_cast<char*>(values[i].data());
				bindings[i].buffer_length = lengths[i];
				bindings[i].length = &lengths[i];
			}
			if (ok && !bindings.empty()) ok = mysql_stmt_bind_param(statement, bindings.data()) == 0;
			if (ok) ok = mysql_stmt_execute(statement) == 0;
			const unsigned int error = ok ? 0 : mysql_stmt_errno(statement);
			if (!ok) last_error_ = mysql_stmt_error(statement);
			mysql_stmt_close(statement);
			if (error == 2006 || error == 2013 || error == 4031) Close();
			return ok;
		}

		std::string Esc(const std::string& in)
		{
			if (!conn_ && !Connect())
				return {};
			std::string out(in.size() * 2 + 1, '\0');
			const unsigned long n = mysql_real_escape_string(conn_, out.data(), in.c_str(),
				static_cast<unsigned long>(in.size()));
			out.resize(n);
			return out;
		}

		// Statement without a result set. Returns affected rows, or -1 on error.
		long long Exec(const std::string& sql)
		{
			if (!Run(sql))
				return -1;
			// Drain any unexpected result set.
			if (MYSQL_RES* res = mysql_store_result(conn_))
				mysql_free_result(res);
			return static_cast<long long>(mysql_affected_rows(conn_));
		}

		// Statement with a result set. Returns nullopt on error.
		std::optional<std::vector<DbRow>> Query(const std::string& sql)
		{
			if (!Run(sql))
				return std::nullopt;

			MYSQL_RES* res = mysql_store_result(conn_);
			std::vector<DbRow> rows;
			if (!res)
			{
				if (mysql_field_count(conn_) == 0)
					return rows;
				last_error_ = mysql_error(conn_);
				return std::nullopt;
			}

			const unsigned int cols = mysql_num_fields(res);
			while (MYSQL_ROW r = mysql_fetch_row(res))
			{
				unsigned long* lens = mysql_fetch_lengths(res);
				DbRow row;
				row.reserve(cols);
				for (unsigned int i = 0; i < cols; ++i)
				{
					if (r[i])
						row.emplace_back(std::string(r[i], lens[i]));
					else
						row.emplace_back(std::nullopt);
				}
				rows.push_back(std::move(row));
			}
			mysql_free_result(res);
			return rows;
		}

	private:
		// Runs a statement, reconnecting once if the server went away.
		bool Run(const std::string& sql)
		{
			for (int attempt = 0; attempt < 2; ++attempt)
			{
				if (!conn_ && !Connect())
					return false;

				if (mysql_real_query(conn_, sql.c_str(), static_cast<unsigned long>(sql.size())) == 0)
					return true;

				const unsigned int err = mysql_errno(conn_);
				last_error_ = mysql_error(conn_);
				// 2006 = server gone away, 2013 = lost connection, 4031 = idle timeout disconnect
				if (err == 2006 || err == 2013 || err == 4031)
				{
					const bool interrupted_transaction = in_transaction_;
					Close();
					if (interrupted_transaction) return false;
					continue;
				}
				return false;
			}
			return false;
		}

		DbConfig cfg_;
		MYSQL* conn_ = nullptr;
		std::string last_error_;
		bool in_transaction_ = false;
	};

	// Single background thread that owns the connection and runs jobs in order.
	// Ordering matters: a logout write queued after a login write must land after it.
	class DbWorker
	{
	public:
		using Job = std::function<void(Db&)>;

		explicit DbWorker(DbConfig cfg) : db_(std::move(cfg)) {}
		~DbWorker() { Stop(); }

		void Start()
		{
			stop_ = false;
			thread_ = std::thread([this] { Loop(); });
		}

		void Stop()
		{
			{
				std::lock_guard lock(mutex_);
				if (stop_)
					return;
				stop_ = true;
			}
			cv_.notify_all();
			if (thread_.joinable())
				thread_.join();
			db_.Close();
		}

		void Post(Job job)
		{
			{
				std::lock_guard lock(mutex_);
				if (stop_)
					return;
				jobs_.push_back(std::move(job));
			}
			cv_.notify_one();
		}

	private:
		void Loop()
		{
			// mysql_thread_init/end are required for Connector/C use on a non-main thread.
			mysql_thread_init();
			for (;;)
			{
				Job job;
				{
					std::unique_lock lock(mutex_);
					cv_.wait(lock, [this] { return stop_ || !jobs_.empty(); });
					if (jobs_.empty())
						break; // stop requested and queue drained
					job = std::move(jobs_.front());
					jobs_.pop_front();
				}
				try
				{
					job(db_);
				}
				catch (...)
				{
					// A failing job must never take the worker down.
				}
			}
			db_.Close();
			mysql_thread_end();
		}

		Db db_;
		std::thread thread_;
		std::mutex mutex_;
		std::condition_variable cv_;
		std::deque<Job> jobs_;
		bool stop_ = true;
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
			{
				try { fn(); }
				catch (...) {}
			}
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
