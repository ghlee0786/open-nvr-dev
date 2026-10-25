#pragma once
// 서버 이벤트 스트림(SSE) 라우트 GET /api/v1/events/stream(PRD R12.4). 이벤트 허브(api/sse_hub.h)는 RouteContext::sse 로
// 받고, nullptr 이면 404 다.
#include "api/route_context.h"
