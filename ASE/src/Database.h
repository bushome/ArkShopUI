#pragma once
// Thin MariaDB Connector/C wrapper. The plugin uses it only on its database worker.

#include "MysqlGuards.h"

#include <optional>
#include <string>
#include <utility>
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

		Db(const Db&) = delete;
		Db& operator=(const Db&) = delete;

		const std::string& LastError() const { return last_error_; }

		bool Connect()
		{
			Close();
			PluginGuards::UniqueMysql connection(mysql_init(nullptr));
			if (!connection)
			{
				last_error_ = "mysql_init failed";
				return false;
			}

			unsigned int timeout = 5;
			mysql_options(connection.get(), MYSQL_OPT_CONNECT_TIMEOUT, &timeout);
			mysql_options(connection.get(), MYSQL_OPT_READ_TIMEOUT, &timeout);
			mysql_options(connection.get(), MYSQL_OPT_WRITE_TIMEOUT, &timeout);
			mysql_options(connection.get(), MYSQL_SET_CHARSET_NAME, "utf8mb4");

			// Connector/C 3.4+ requires TLS and verifies the server certificate by default, which fails
			// against a MariaDB server without TLS ("SSL is required, but the server does not support it").
			// Ssl=false: never use TLS. Ssl=true: require TLS but accept a self-signed server certificate.
			my_bool enforce = cfg_.ssl ? 1 : 0;
			my_bool verify = 0;
			mysql_optionsv(connection.get(), MYSQL_OPT_SSL_ENFORCE, &enforce);
			mysql_optionsv(connection.get(), MYSQL_OPT_SSL_VERIFY_SERVER_CERT, &verify);

			if (!mysql_real_connect(connection.get(), cfg_.host.c_str(), cfg_.user.c_str(), cfg_.password.c_str(),
				cfg_.database.c_str(), cfg_.port, nullptr, 0))
			{
				last_error_ = mysql_error(connection.get());
				return false;
			}
			// All formatted timestamps are UTC, on every (re)connect.
			mysql_query(connection.get(), "SET time_zone='+00:00'");
			conn_ = std::move(connection);
			return true;
		}

		void Close() noexcept
		{
			conn_.reset();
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

		void RollbackTransaction() noexcept
		{
			// Preserve the job's error. If rollback fails, closing the connection aborts the transaction.
			if (in_transaction_ && mysql_query(conn_.get(), "ROLLBACK") != 0)
				Close();
			in_transaction_ = false;
		}

		// Bound UTF-8 strings, including quotes/backslashes, are independent of the server's sql_mode.
		// Never replay an individual write after connection loss: its caller retries the whole snapshot.
		bool ExecParams(const std::string& sql, const std::vector<std::string>& values)
		{
			if (!conn_ && !Connect()) return false;
			std::vector<MYSQL_BIND> bindings(values.size());
			std::vector<unsigned long> lengths(values.size());
			PluginGuards::UniqueMysqlStatement statement(mysql_stmt_init(conn_.get()));
			if (!statement) { last_error_ = mysql_error(conn_.get()); return false; }
			bool ok = mysql_stmt_prepare(statement.get(), sql.c_str(), static_cast<unsigned long>(sql.size())) == 0;
			if (ok && mysql_stmt_param_count(statement.get()) != values.size())
			{
				last_error_ = "prepared statement parameter count mismatch";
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
			if (ok && !bindings.empty()) ok = mysql_stmt_bind_param(statement.get(), bindings.data()) == 0;
			if (ok) ok = mysql_stmt_execute(statement.get()) == 0;
			if (!ok)
			{
				const unsigned int error = mysql_stmt_errno(statement.get());
				last_error_ = mysql_stmt_error(statement.get());
				if (error == 2006 || error == 2013 || error == 4031)
				{
					statement.reset(); // The statement must close before its connection.
					Close();
				}
			}
			return ok;
		}

		std::string Esc(const std::string& in)
		{
			if (!conn_ && !Connect())
				return {};
			std::string out(in.size() * 2 + 1, '\0');
			const unsigned long n = mysql_real_escape_string(conn_.get(), out.data(), in.c_str(),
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
			const PluginGuards::UniqueMysqlResult result(mysql_store_result(conn_.get()));
			return static_cast<long long>(mysql_affected_rows(conn_.get()));
		}

		// Statement with a result set. Returns nullopt on error.
		std::optional<std::vector<DbRow>> Query(const std::string& sql)
		{
			if (!Run(sql))
				return std::nullopt;

			const PluginGuards::UniqueMysqlResult res(mysql_store_result(conn_.get()));
			std::vector<DbRow> rows;
			if (!res)
			{
				if (mysql_field_count(conn_.get()) == 0)
					return rows;
				last_error_ = mysql_error(conn_.get());
				return std::nullopt;
			}

			const unsigned int cols = mysql_num_fields(res.get());
			while (MYSQL_ROW r = mysql_fetch_row(res.get()))
			{
				unsigned long* lens = mysql_fetch_lengths(res.get());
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

				if (mysql_real_query(conn_.get(), sql.c_str(), static_cast<unsigned long>(sql.size())) == 0)
					return true;

				const unsigned int err = mysql_errno(conn_.get());
				last_error_ = mysql_error(conn_.get());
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
		PluginGuards::UniqueMysql conn_;
		std::string last_error_;
		bool in_transaction_ = false;
	};

	// Rolls back a snapshot that returns early or throws after beginning a transaction.
	class Transaction
	{
	public:
		explicit Transaction(Db& db) : db_(db.BeginTransaction() ? &db : nullptr) {}
		Transaction(const Transaction&) = delete;
		Transaction& operator=(const Transaction&) = delete;
		~Transaction() { if (db_) db_->RollbackTransaction(); }

		explicit operator bool() const { return db_ != nullptr; }

		bool Commit()
		{
			if (!db_ || !db_->CommitTransaction()) return false;
			db_ = nullptr;
			return true;
		}

	private:
		Db* db_;
	};
}
