//
// This file is part of the aMule Project.
//
// Copyright (c) 2003-2026 aMule Team ( https://amule-org.github.io )
//
// Any parts of this program derived from the xMule, lMule or eMule project,
// or contributed by third-party developers are copyrighted by their
// respective authors.
//
// This program is free software; you can redistribute it and/or modify
// it under the terms of the GNU General Public License as published by
// the Free Software Foundation; either version 2 of the License, or
// (at your option) any later version.
//
// This program is distributed in the hope that it will be useful,
// but WITHOUT ANY WARRANTY; without even the implied warranty of
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
// GNU General Public License for more details.
//
// You should have received a copy of the GNU General Public License
// along with this program; if not, write to the Free Software
// Foundation, Inc., 59 Temple Place, Suite 330, Boston, MA 02111-1307 USA
//

// CHttpServer::Stop() must not return while a streaming handler still runs: amuleapi frees
// the event bus and the dispatcher the handler uses right after it.

#include <muleunit/test.h>

#include "HttpServer.h"

#include "WarningsPush_Asio.h"
#include <boost/asio/io_context.hpp>
#include <boost/asio/ip/tcp.hpp>
#include <boost/asio/write.hpp>
#include "WarningsPop.h"

#include <atomic>
#include <chrono>
#include <memory>
#include <string>
#include <thread>

using namespace muleunit;

namespace asio = boost::asio;
using tcp = asio::ip::tcp;

DECLARE_SIMPLE(HttpServerStop)

namespace
{

struct HandlerState
{
	// Write() calls started. Counted before the call: on Windows the first one blocks.
	std::atomic<unsigned> writes{ 0 };
	std::atomic<bool> returned{ false };
};

unsigned FreePort()
{
	asio::io_context ioc;
	tcp::acceptor acceptor(ioc, tcp::endpoint(asio::ip::address_v4::loopback(), 0));
	return acceptor.local_endpoint().port();
}

// True once the write count stops moving, that is the handler is blocked in a write.
bool WaitForStall(const HandlerState &state)
{
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
	unsigned last = 0;
	int still = 0;
	while (std::chrono::steady_clock::now() < deadline) {
		std::this_thread::sleep_for(std::chrono::milliseconds(100));
		const unsigned now = state.writes.load();
		still = (now > 0 && now == last) ? still + 1 : 0;
		if (still >= 3)
			return true;
		last = now;
	}
	return false;
}

} // namespace

TEST(HttpServerStop, WaitsForStreamBlockedOnPeer)
{
	auto state = std::make_shared<HandlerState>();
	CHttpServer server;
	unsigned port = 0;
	bool started = false;
	for (int attempt = 0; attempt < 5 && !started; ++attempt) {
		port = FreePort();
		started = server.Start(
			"127.0.0.1",
			port,
			[](const CHttpServer::Request &) { return CHttpServer::Response{}; },
			[](const CHttpServer::Request &) { return true; },
			[state](const CHttpServer::Request &,
				CHttpServer::Writer &writer,
				unsigned &,
				std::string &,
				std::map<std::string, std::string> &) {
				const std::string chunk(64 * 1024, 'x');
				do {
					++state->writes;
				} while (writer.Write(chunk));
				state->returned = true;
			});
	}
	ASSERT_TRUE(started);

	// A peer that sends its request and never reads, with a small window so the server's
	// writes block soon.
	asio::io_context ioc;
	tcp::socket client(ioc);
	client.open(tcp::v4());
	client.set_option(asio::socket_base::receive_buffer_size(4096));
	boost::system::error_code ec;
	client.connect(
		tcp::endpoint(asio::ip::address_v4::loopback(), static_cast<unsigned short>(port)), ec);
	ASSERT_TRUE(!ec);
	const std::string request = "GET /events HTTP/1.1\r\nHost: localhost\r\n\r\n";
	asio::write(client, asio::buffer(request), ec);
	ASSERT_TRUE(!ec);

	ASSERT_TRUE(WaitForStall(*state));
	ASSERT_TRUE(!state->returned.load());

	const auto stop_started = std::chrono::steady_clock::now();
	server.Stop();
	const auto stop_took = std::chrono::steady_clock::now() - stop_started;
	ASSERT_TRUE(state->returned.load());
	// Stop() stops waiting after 5 s. Taking that long means the write did not wake, which on
	// Windows still ends with `returned` set: the io_context closes the socket on its way out.
	ASSERT_TRUE(stop_took < std::chrono::seconds(4));
}
