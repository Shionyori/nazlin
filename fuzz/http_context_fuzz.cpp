#include "core/buffer.h"
#include "http/httpcontext.h"

#include <cstddef>
#include <cstdint>

namespace
{
void fuzzOne(const uint8_t* data, size_t size)
{
    HttpContext context;
    Buffer buffer;
    buffer.append(reinterpret_cast<const char*>(data), size);

    for (int i = 0; i < 16; ++i)
    {
        const auto result = context.parseRequest(&buffer);
        if (result != HttpContext::ParseResult::Ok || !context.getAll())
        {
            break;
        }

        const HttpRequest& request = context.request();
        (void)request.header("host");
        (void)request.headerValues("cookie");
        (void)request.contentLength();
        (void)request.isKeepAlive();
        context.reset();
    }
}
} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size)
{
    fuzzOne(data, size);
    return 0;
}
