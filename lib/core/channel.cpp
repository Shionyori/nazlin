#include "core/channel.h"

void Channel::handleEvent() {
    // 优先检测错误事件
    if ((revents & (EPOLLHUP | EPOLLERR))) {
        if (errorCallback) {
            errorCallback();
        }
        return; // 处理错误事件后立即结束，不再继续处理其他事件
    }
    if ((revents & EPOLLIN) && readCallback) {
        readCallback();
    }
    if ((revents & EPOLLOUT) && writeCallback) {
        writeCallback();
    }
}