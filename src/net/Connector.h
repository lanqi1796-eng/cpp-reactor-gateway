
#pragma once

#include "TimerQueue.h"

#include <netinet/in.h>
#include <functional>
#include <memory>

class EventLoop;
class Channel;

class Connector :
    public std::enable_shared_from_this<Connector>
{
public:
    enum class State
    {
        Disconnected,
        Connecting,
        Connected
    };

    using NewConnectionCallback =
        std::function<void(int)>;

    using ErrorCallback =
        std::function<void(int)>;

    Connector(
        EventLoop* loop,
        const sockaddr_in& serverAddr,
        double timeoutSeconds = 3.0
    );

    ~Connector();

    Connector(const Connector&) = delete;
    Connector& operator=(const Connector&) = delete;

    void start();

    void stop();

    void setNewConnectionCallback(
        NewConnectionCallback cb
    );

    void setErrorCallback(
        ErrorCallback cb
    );

    State state() const;

private:
    void connectSocket();

    void connecting();

    void handleWrite();

    void handleError();

    void handleTimeout();

    int getSocketError() const;

    void removeChannel();

    void cancelTimeout();

    void succeed();

    void fail(int error);

private:
    EventLoop* loop_;

    sockaddr_in serverAddr_;

    State state_ = State::Disconnected;

    int fd_ = -1;

    std::shared_ptr<Channel> channel_;

    TimerId timeoutId_ = 0;

    double timeoutSeconds_;

    bool started_ = false;

    NewConnectionCallback newConnectionCallback_;

    ErrorCallback errorCallback_;
};