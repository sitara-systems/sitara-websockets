// Copyright (c) 2022 Nathan S Lachenmyer
//
// MIT License
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <string>
#include <system_error>
#include <thread>
#include <utility>
#include <websocketpp/client.hpp>
#include <websocketpp/config/asio_client.hpp>

#include "Connection.h"
#include "Endpoint.h"

namespace sitara {
namespace websocket {
class Client : public Endpoint {
   public:
    Client() : Endpoint() {
        mClient.clear_access_channels(websocketpp::log::alevel::all);
        mClient.clear_error_channels(websocketpp::log::elevel::all);
        mClient.init_asio();
        mClient.set_tls_init_handler(std::bind(&Client::onTlsInit, std::placeholders::_1));
        mClient.start_perpetual();
        mThread = std::thread(
            &websocketpp::client<websocketpp::config::asio_tls_client>::run,
            &mClient);
    }

    // wss:// connections negotiate encryption using this context; certificate
    // verification is intentionally left at the OpenSSL default (no peer
    // verification) since this machine's OpenSSL install has no CA bundle
    // configured, which was confirmed to break verification against the
    // Meteor Galaxy TLS endpoint this client talks to.
    static websocketpp::lib::shared_ptr<websocketpp::lib::asio::ssl::context>
    onTlsInit(websocketpp::connection_hdl) {
        namespace asio_ssl = websocketpp::lib::asio::ssl;
        websocketpp::lib::shared_ptr<asio_ssl::context> ctx =
            websocketpp::lib::make_shared<asio_ssl::context>(
                asio_ssl::context::tlsv12_client);
        try {
            ctx->set_options(asio_ssl::context::default_workarounds |
                             asio_ssl::context::no_sslv2 |
                             asio_ssl::context::no_sslv3 |
                             asio_ssl::context::single_dh_use);
        } catch (std::exception& e) {
            std::printf("TLS init error: %s\n", e.what());
        }
        return ctx;
    }

    ~Client() {
        mClient.stop_perpetual();

        for (std::map<int, std::shared_ptr<Connection>>::const_iterator it =
                 mConnectionList.begin();
             it != mConnectionList.end(); ++it) {
            if (it->second->getStatus() != ConnectionStatus::OPEN) {
                // Only close open connections
                continue;
            }

            std::printf("Closing connection %d\n", it->second->getId());

            std::error_code errorCode;

            mClient.close(it->second->getHandle(),
                          websocketpp::close::status::going_away, "",
                          errorCode);
            if (errorCode) {
                std::printf("Error closing connection %d: %s\n",
                            it->second->getId(), errorCode.message().c_str());
            }
        }

        if (mThread.joinable()) {
            mThread.join();
        }
    }

    std::shared_ptr<Connection> createConnection(
        int id,
        websocketpp::client<websocketpp::config::asio_tls_client>::connection_ptr
            connection) {
        std::shared_ptr<Connection> newConnection(new Connection(
            mNextId, connection->get_handle(), connection->get_uri()->str()));
        mConnectionList.insert(std::make_pair(mNextId, newConnection));
        mHandleMap.insert(
            std::make_pair(connection->get_handle(), newConnection));
        return newConnection;
    }

    int connect(const std::string& uri) {
        std::error_code errorCode;
        websocketpp::client<websocketpp::config::asio_tls_client>::connection_ptr
            connection = mClient.get_connection(uri, errorCode);
        if (errorCode) {
            std::printf("Connect initialization error: %s\n",
                        errorCode.message().c_str());
            return -1;
        }

        mNextId++;
        std::shared_ptr<Connection> newConnection =
            createConnection(mNextId, connection);

        connection->set_open_handler(std::bind(
            &Client::onOpen, newConnection, &mClient, std::placeholders::_1));

        connection->set_fail_handler(std::bind(
            &Client::onFail, newConnection, &mClient, std::placeholders::_1));

        connection->set_close_handler(std::bind(
            &Client::onClose, newConnection, &mClient, std::placeholders::_1));

        connection->set_message_handler(
            std::bind(&Client::onReceive, newConnection, &mClient,
                      std::placeholders::_1, std::placeholders::_2));

        mClient.connect(connection);
        return mNextId;
    }

    void close(int id,
               websocketpp::close::status::value close_code =
                   websocketpp::close::status::normal) {
        std::error_code errorCode;
        std::shared_ptr<Connection> connection = getConnection(id);
        if (connection != nullptr) {
            mClient.close(connection->getHandle(), close_code, "", errorCode);
            if (errorCode) {
                std::printf("Error initiating close: %s\n",
                            errorCode.message().c_str());
            }
        }
    }

    void send(int id, const std::string& message) {
        std::error_code errorCode;
        std::shared_ptr<Connection> connection = getConnection(id);
        websocketpp::client<websocketpp::config::asio_tls_client>::message_ptr
            messagePtr;
        if (connection != nullptr) {
            mClient.send(connection->getHandle(), message,
                         websocketpp::frame::opcode::text, errorCode);
            if (errorCode) {
                std::printf("Error sending message: %s\n",
                            errorCode.message().c_str());
                return;
            }
            // messagePtr->set_payload(message);
            // connection->recordMessage(messagePtr);
        }
    }

    void send(int id, void const* payload, size_t length) {
        std::error_code errorCode;
        std::shared_ptr<Connection> connection = getConnection(id);
        websocketpp::client<websocketpp::config::asio_tls_client>::message_ptr
            messagePtr;
        if (connection != nullptr) {
            mClient.send(connection->getHandle(), payload, length,
                         websocketpp::frame::opcode::binary, errorCode);
            if (errorCode) {
                std::printf("Error sending message: %s\n",
                            errorCode.message().c_str());
                return;
            }
        }
        // messagePtr->set_payload(payload, length);
        // connection->recordMessage(messagePtr);
    }

    void send(int id,
              websocketpp::client<websocketpp::config::asio_tls_client>::message_ptr
                  message) {
        std::error_code errorCode;
        std::shared_ptr<Connection> connection = getConnection(id);
        if (connection != nullptr) {
            mClient.send(connection->getHandle(), message, errorCode);
            if (errorCode) {
                std::printf("Error sending message: %s\n",
                            errorCode.message().c_str());
                return;
            }
            connection->recordMessage(message);
        }
    }

    static void onOpen(
        std::shared_ptr<Connection> connection,
        websocketpp::client<websocketpp::config::asio_tls_client>* client,
        websocketpp::connection_hdl handle) {
        connection->setStatus(ConnectionStatus::OPEN);
        websocketpp::client<websocketpp::config::asio_tls_client>::connection_ptr
            clientConnection = client->get_con_from_hdl(handle);
        connection->setEndpoint(
            clientConnection->get_response_header("Server"));
        std::printf("Client Connected!\n");
        connection->printStatus();
        connection->callOnOpenFn(connection, client, handle);
    }

    static void onFail(
        std::shared_ptr<Connection> connection,
        websocketpp::client<websocketpp::config::asio_tls_client>* client,
        websocketpp::connection_hdl handle) {
        std::printf("Client failed to connect.\n");
        connection->setStatus(ConnectionStatus::FAILED);
        websocketpp::client<websocketpp::config::asio_tls_client>::connection_ptr
            clientConnection = client->get_con_from_hdl(handle);
        connection->setEndpoint(
            clientConnection->get_response_header("Server"));
        connection->setError(clientConnection->get_ec().message());
        connection->callOnFailFn(connection, client, handle);
    }

    static void onClose(
        std::shared_ptr<Connection> connection,
        websocketpp::client<websocketpp::config::asio_tls_client>* client,
        websocketpp::connection_hdl handle) {
        connection->setStatus(ConnectionStatus::CLOSED);
        websocketpp::client<websocketpp::config::asio_tls_client>::connection_ptr
            clientConnection = client->get_con_from_hdl(handle);
        // sprintf would be sloppy here, so I'm using stringstreams
        // I'm not typically a fan of stringstreams :(
        std::stringstream s;
        s << "Close Code: " << clientConnection->get_remote_close_code() << " ("
          << websocketpp::close::status::get_string(
                 clientConnection->get_remote_close_code())
          << "), Close Reason: " << clientConnection->get_remote_close_reason();
        connection->setError(s.str());
        connection->callOnCloseFn(connection, client, handle);
    }

    static void onReceive(
        std::shared_ptr<Connection> connection,
        websocketpp::client<websocketpp::config::asio_tls_client>* client,
        websocketpp::connection_hdl handle,
        websocketpp::client<websocketpp::config::asio_tls_client>::message_ptr
            message) {
        connection->callOnReceiveFn(handle, message);
        connection->recordMessage(message);
    }

   protected:
    websocketpp::client<websocketpp::config::asio_tls_client> mClient;
    std::thread mThread;
};
}  // namespace websocket
}  // namespace sitara