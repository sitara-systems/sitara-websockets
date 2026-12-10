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

#include <atomic>
#include <chrono>
#include <cstdint>
#include <map>
#include <mutex>
#include <random>
#include <string>

#include "../Client.h"
#include "jsoncpp/json.h"

namespace sitara {
namespace websocket {
namespace ddp {
enum SubscriptionStatus { READY, CONNECTING, UNSUBSCRIBED };
}

class DDPClient : public Client {
   public:
    DDPClient();
    ~DDPClient();
    int connect(const std::string& uri);
    bool isConnected();
    // Seconds since the last message of any kind (including server pings)
    // was received on this connection. A silently-dropped socket (e.g. a
    // NAT/firewall idle eviction that sends neither a close frame nor a
    // TCP reset) never fires onClose/onFail, so callers should treat a
    // large value here as a dead connection and force a reconnect.
    double secondsSinceLastMessage();
    ddp::SubscriptionStatus getSubscriptionStatus(
        const std::string& subscriptionName);
    std::string subscribe(const std::string& name);
    void unsubscribe(const std::string& subscriptionId);
    // Forgets all subscription bookkeeping (name/id/status). subscribe()
    // uses map::insert, which leaves an existing "name" entry (and its
    // last-known status, e.g. READY) untouched -- so after reconnecting a
    // dropped socket, getSubscriptionStatus() would keep reporting the old
    // connection's stale READY instead of CONNECTING/UNSUBSCRIBED on the
    // new one, and the caller would wrongly think it has a live
    // subscription without ever having resent "sub". Call this before
    // re-subscribing on a fresh connection.
    void resetSubscriptions();
    void setOnAddedFn(std::function<void(std::string collection,
                                         std::string documentId,
                                         Json::Value fields)> fn);
    void setOnChangedFn(std::function<void(std::string collection,
                                           std::string documentId,
                                           Json::Value fields)> fn);
    void setOnRemovedFn(
        std::function<void(std::string collection, std::string documentId)> fn);
    std::string toString(const Json::Value& json);

   protected:
    unsigned int generateRandomCharacter();
    std::string generateId();
    int mConnectionId;
    Json::Reader mJsonReader;
    std::atomic<bool> mIsConnected;
    std::atomic<int64_t> mLastMessageTimeMs;
    bool mIsReady;
    std::string mSession;
    std::mutex mSubscriptionMutex;
    std::map<std::string, std::string> mSubscriptionMap;
    std::map<std::string, ddp::SubscriptionStatus> mSubscriptionStatus;
    std::function<void(std::string collection,
                       std::string documentId,
                       Json::Value fields)>
        mOnAddedFn;
    std::function<void(std::string collection,
                       std::string documentId,
                       Json::Value fields)>
        mOnChangedFn;
    std::function<void(std::string collection, std::string documentId)>
        mOnRemovedFn;
};
}  // namespace websocket
}  // namespace sitara
