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

#include "ddp/DDPClient.h"

namespace sitara {
namespace websocket {

namespace {
int64_t nowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
}  // namespace

DDPClient::DDPClient() : Client() {
    mConnectionId = -1;
    mIsConnected = false;
    mLastMessageTimeMs = nowMs();
    mOnAddedFn = nullptr;
    mOnChangedFn = nullptr;
    mOnRemovedFn = nullptr;
}

DDPClient::~DDPClient() = default;

double DDPClient::secondsSinceLastMessage() {
    return (nowMs() - mLastMessageTimeMs.load()) / 1000.0;
}

int DDPClient::connect(const std::string& uri) {
    mConnectionId = Client::connect(uri);
    std::shared_ptr<sitara::websocket::Connection> connection =
        getConnection(mConnectionId);
    if (connection == nullptr) {
        return mConnectionId;
    }

    connection->setOnOpenFn(
        [&](std::shared_ptr<Connection> connection,
            websocketpp::client<websocketpp::config::asio_tls_client>* client,
            websocketpp::connection_hdl handle) {
            Json::Value openMsg;
            openMsg["msg"] = "connect";
            if (!mSession.empty()) {
                openMsg["session"] = mSession;
            }
            openMsg["version"] = "1";
            openMsg["support"] = Json::arrayValue;
            openMsg["support"].append("1");

            Json::StyledWriter writer;
            send(mConnectionId, writer.write(openMsg));
            mLastMessageTimeMs = nowMs();
        });

    // A real close/fail still leaves mIsConnected stuck at whatever the last
    // DDP-level "connected"/"failed" message set it to -- those are
    // Meteor-protocol messages, not transport events, so a true socket
    // close or connect failure never reached this flag before. Clearing it
    // here lets callers' isConnected() checks notice a real disconnect
    // instead of believing the stale connection is still good forever.
    connection->setOnCloseFn(
        [&](std::shared_ptr<Connection> connection,
            websocketpp::client<websocketpp::config::asio_tls_client>* client,
            websocketpp::connection_hdl handle) { mIsConnected = false; });

    connection->setOnFailFn(
        [&](std::shared_ptr<Connection> connection,
            websocketpp::client<websocketpp::config::asio_tls_client>* client,
            websocketpp::connection_hdl handle) { mIsConnected = false; });

    connection->setOnReceiveFn(
        [&](websocketpp::connection_hdl handle,
            websocketpp::client<websocketpp::config::asio_tls_client>::message_ptr
                message) {
            // std::printf("Received Message : %s\n\n",
            // message->get_payload().c_str());

            // Count every inbound frame -- including ones below that end up
            // ignored -- as a sign the connection is alive, so a silent
            // NAT/firewall idle-eviction (no close frame, no RST) is still
            // caught by secondsSinceLastMessage() even though it never
            // triggers setOnCloseFn/setOnFailFn above.
            mLastMessageTimeMs = nowMs();

            Json::Value receivedMsg;
            mJsonReader.parse(message->get_payload(), receivedMsg);

            if (receivedMsg["msg"].isNull()) {
                std::cout << "Received null message" << std::endl;
            } else if (receivedMsg["msg"].asString() == "connected") {
                std::cout << "Successfully connected to DDP Server."
                          << std::endl;
                mIsConnected = true;
            } else if (receivedMsg["msg"].asString() == "failed") {
                if (receivedMsg["version"].asString() != "1") {
                    std::cout
                        << "Server requires an incompatible version of DDP ("
                        << receivedMsg["version"].asString() << ")"
                        << std::endl;
                    std::cout << "DDPClient will not try to reconnect."
                              << std::endl;
                    close(mConnectionId,
                          websocketpp::close::status::protocol_error);
                } else {
                    std::cout << "DDPClient failed to connect to DDP Server.  "
                                 "Protocol number (1) is correct; please "
                                 "investigate error further."
                              << std::endl;
                }
                mIsConnected = false;
            } else if (receivedMsg["msg"].asString() == "ping") {
                Json::Value response;
                response["msg"] = "pong";
                if (!receivedMsg["id"].asString().empty()) {
                    response["id"] = receivedMsg["id"].asString();
                }

                Json::StyledWriter writer;
                send(mConnectionId, writer.write(response));
            } else if (receivedMsg["msg"].asString() == "added") {
                if (mOnAddedFn) {
                    mOnAddedFn(receivedMsg["collection"].asString(),
                               receivedMsg["id"].asString(),
                               receivedMsg["fields"]);
                }
            } else if (receivedMsg["msg"].asString() == "changed") {
                if (mOnChangedFn) {
                    mOnChangedFn(receivedMsg["collection"].asString(),
                                 receivedMsg["id"].asString(),
                                 receivedMsg["fields"]);
                }
            } else if (receivedMsg["msg"].asString() == "removed") {
                if (mOnRemovedFn) {
                    mOnRemovedFn(receivedMsg["collection"].asString(),
                                 receivedMsg["id"].asString());
                }
            } else if (receivedMsg["msg"].asString() == "ready") {
                std::lock_guard<std::mutex> lock(mSubscriptionMutex);
                for (Json::Value::ArrayIndex i = 0;
                     i != receivedMsg["subs"].size(); i++) {
                    mSubscriptionStatus[receivedMsg["subs"][i].asString()] =
                        ddp::SubscriptionStatus::READY;
                }
            } else if (receivedMsg["msg"].asString() == "error") {
                std::cout << "Received Error!" << std::endl;
                std::cout << message->get_payload() << std::endl;
            } else if (receivedMsg["msg"].asString() == "nosub") {
                std::lock_guard<std::mutex> lock(mSubscriptionMutex);
                mSubscriptionStatus[receivedMsg["id"].asString()] =
                    ddp::SubscriptionStatus::UNSUBSCRIBED;
            }
        });

    return mConnectionId;
}

bool DDPClient::isConnected() {
    return mIsConnected;
}

ddp::SubscriptionStatus DDPClient::getSubscriptionStatus(
    const std::string& subscriptionName) {
    std::lock_guard<std::mutex> lock(mSubscriptionMutex);
    auto nameIt = mSubscriptionMap.find(subscriptionName);
    if (nameIt == mSubscriptionMap.end()) {
        // not subscribed yet
        return ddp::SubscriptionStatus::UNSUBSCRIBED;
    }
    auto statusIt = mSubscriptionStatus.find(nameIt->second);
    if (statusIt == mSubscriptionStatus.end()) {
        return ddp::SubscriptionStatus::UNSUBSCRIBED;
    }
    return statusIt->second;
}

std::string DDPClient::subscribe(const std::string& name) {
    std::string subscriptionId = generateId();

    Json::Value subMsg;
    subMsg["msg"] = "sub";
    if (!mSession.empty()) {
        subMsg["session"] = mSession;
    }
    subMsg["id"] = subscriptionId;
    subMsg["name"] = name;

    Json::StyledWriter writer;
    send(mConnectionId, writer.write(subMsg));

    {
        std::lock_guard<std::mutex> lock(mSubscriptionMutex);
        mSubscriptionMap.insert(std::make_pair(name, subscriptionId));
        mSubscriptionStatus.insert(std::make_pair(
            subscriptionId, ddp::SubscriptionStatus::CONNECTING));
    }

    return subscriptionId;
}

void DDPClient::unsubscribe(const std::string& subscriptionId) {
    Json::Value unsubMsg;
    unsubMsg["msg"] = "unsub";
    unsubMsg["id"] = subscriptionId;

    Json::StyledWriter writer;
    send(mConnectionId, writer.write(unsubMsg));
}

void DDPClient::resetSubscriptions() {
    std::lock_guard<std::mutex> lock(mSubscriptionMutex);
    mSubscriptionMap.clear();
    mSubscriptionStatus.clear();
}

void DDPClient::setOnAddedFn(std::function<void(std::string collection,
                                                std::string documentId,
                                                Json::Value fields)> fn) {
    mOnAddedFn = fn;
}

void DDPClient::setOnChangedFn(std::function<void(std::string collection,
                                                  std::string documentId,
                                                  Json::Value fields)> fn) {
    mOnChangedFn = fn;
}

void DDPClient::setOnRemovedFn(
    std::function<void(std::string collection, std::string documentId)> fn) {
    mOnRemovedFn = fn;
}

unsigned int DDPClient::generateRandomCharacter() {
    std::random_device rd;
    std::mt19937 gen(rd());
    std::uniform_int_distribution<> dis(0, 255);
    return dis(gen);
}

std::string DDPClient::generateId() {
    std::stringstream ss;
    for (auto i = 0; i < 16; i++) {
        const auto rc = generateRandomCharacter();
        std::stringstream hexstream;
        hexstream << std::hex << rc;
        auto hex = hexstream.str();
        ss << (hex.length() < 2 ? '0' + hex : hex);
    }
    return ss.str();
}

std::string DDPClient::toString(const Json::Value& json) {
    Json::StyledWriter writer;
    return writer.write(json);
}
}  // namespace websocket
}  // namespace sitara