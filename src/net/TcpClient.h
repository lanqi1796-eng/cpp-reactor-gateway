#pragma once
#include "Connector.h"
#include "Connection.h"
#include <memory>
#include <functional>
#include <netinet/in.h>
class TcpClient: public std::enable_shared_from_this<TcpClient> {
public:
    using ConnectionPtr=std::shared_ptr<Connection>;
    using ConnectionCallback=std::function<void(const ConnectionPtr&)>;
    using ErrorCallback=std::function<void(int)>;
    TcpClient(EventLoop* loop,const sockaddr_in& serverAddr,double connectTimeout=3.0);
    ~TcpClient();
    TcpClient(const TcpClient&)=delete;
    TcpClient& operator=(const TcpClient&)=delete;
    void connect(); void disconnect(); void stop();
    ConnectionPtr connection() const;
    EventLoop* getLoop() const;
    void setConnectionCallback(ConnectionCallback cb);
    void setMessageCallback(Connection::MessageCallback cb);
    void setCloseCallback(Connection::CloseCallback cb);
    void setErrorCallback(ErrorCallback cb);
private:
    void newConnection(int fd);
    void removeConnection(Connection* conn);
    void handleConnectError(int error);
    EventLoop* loop_;
    std::shared_ptr<Connector> connector_;
    ConnectionPtr connection_;
    ConnectionCallback connectionCallback_;
    Connection::MessageCallback messageCallback_;
    Connection::CloseCallback closeCallback_;
    ErrorCallback errorCallback_;
    bool started_=false,stopping_=false;
};
