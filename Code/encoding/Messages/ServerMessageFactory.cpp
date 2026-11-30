#pragma once

#include <Messages/ServerMessageFactory.h>
#include <ReadCount.h>

static std::function<UniquePtr<ServerMessage>(TiltedPhoques::Buffer::Reader& aReader)> s_serverMessageExtractor[kServerOpcodeMax];

namespace details
{
static struct ServerMessageFactoryInit
{
    ServerMessageFactoryInit()
    {
        auto extractor = [](auto& x)
        {
            using T = typename std::remove_reference_t<decltype(x)>::Type;

            s_serverMessageExtractor[T::Opcode] = [](TiltedPhoques::Buffer::Reader& aReader)
            {
                auto ptr = TiltedPhoques::MakeUnique<T>();
                ptr->DeserializeRaw(aReader);
                return TiltedPhoques::CastUnique<ServerMessage>(std::move(ptr));
            };

            return false;
        };

        ServerMessageFactory::Visit(extractor);
    }
} s_ServerMessageFactoryInit;
} // namespace details

UniquePtr<ServerMessage> ServerMessageFactory::Extract(TiltedPhoques::Buffer::Reader& aReader) const noexcept
{
    // Strict decoding (EVB-NET-01 N2): reject a message whose decoder read past the real end of the payload.
    UniquePtr<ServerMessage> message;
    const bool ok = DecodeStrict(aReader,
                                 [&message](TiltedPhoques::Buffer::Reader& aStrictReader)
                                 {
                                     uint64_t data = 0;
                                     if (!aStrictReader.ReadBits(data, sizeof(ServerOpcode) * 8) || data >= kServerOpcodeMax) [[unlikely]]
                                         return false;

                                     message = s_serverMessageExtractor[static_cast<ServerOpcode>(data)](aStrictReader);
                                     return message != nullptr;
                                 });
    if (!ok)
        return {nullptr};
    return message;
}
