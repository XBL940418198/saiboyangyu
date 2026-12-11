#pragma once

// 启动热点、网页服务与家庭 WiFi 连接。必须在显示初始化之后调用。
bool startWebUi();

// 在主循环里调用，处理 DNS 与 HTTP 请求。
void pollWebUi();
