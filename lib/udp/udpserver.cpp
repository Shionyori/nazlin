#include "udp/udpserver.h"
#include "base/logger.h"

#include <iostream>

UdpServer::~UdpServer() {
    server.close();
}

void UdpServer::start(const std::string &ip, int port)
{
    if (!server.create(AF_INET, SOCK_DGRAM, IPPROTO_UDP))
    {
        LOG_ERROR("udp") << "Server create failed";
        return;
    }

    if (!server.bind(ip, port))
    {
        LOG_ERROR("udp") << "Server bind failed";
        return;
    }

    LOG_INFO("udp") << "Server listening on " << ip << ":" << port;
}

void UdpServer::run()
{
    while (true)
    {
        std::string client_ip;
        int client_port;
        
        std::string data = server.recvFrom(1024, client_ip, client_port);
        if (!data.empty())
        {
            LOG_INFO("udp") << "Received from " << client_ip << ":" << client_port << " - " << data;

            // 回显数据
            server.sendTo(data, client_ip, client_port);
        }
    }
}