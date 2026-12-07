#pragma once
#include "Directory.hpp"
#include <boost/asio/ip/tcp.hpp>
#include <boost/beast/http/message.hpp>
#include <boost/beast/http/string_body.hpp>

namespace gp
{
using Request = boost::beast::http::request<
    boost::beast::http::string_body>;
void upgrade(
    net::ip::tcp::socket socket,
    Request request,
    Directory& directory,
    std::shared_ptr<void> connection
);
} // namespace gp
