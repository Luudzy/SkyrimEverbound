#pragma once

#include <Messages/ClientMessageFactory.h>
#include <ReadCount.h>

static std::function<UniquePtr<ClientMessage>(TiltedPhoques::Buffer::Reader& aReader)> s_clientMessageExtractor[kClientOpcodeMax];

namespace details
{
static struct ClientMessageFactoryInit
{
    ClientMessageFactoryInit()
    {
        auto extractor = [](auto& x)
        {
            using T = typename std::remove_reference_t<decltype(x)>::Type;

            s_clientMessageExtractor[T::Opcode] = [](TiltedPhoques::Buffer::Reader& aReader)
            {
                auto ptr = TiltedPhoques::MakeUnique<T>();
                ptr->DeserializeRaw(aReader);
                return TiltedPhoques::CastUnique<ClientMessage>(std::move(ptr));
            };

            return false;
        };

        ClientMessageFactory::Visit(extractor);
    }
} s_ClientMessageFactoryInit;
} // namespace details

UniquePtr<ClientMessage> ClientMessageFactory::Extract(TiltedPhoques::Buffer::Reader& aReader) const noexcept
{
    // Strict decoding (EVB-NET-01 N2): a message whose decoder read past the real end of the payload is truncated or
    // malformed and is rejected here, before anything is dispatched, so it can never mutate server state.
    UniquePtr<ClientMessage> message;
    const bool ok = DecodeStrict(aReader,
                                 [&message](TiltedPhoques::Buffer::Reader& aStrictReader)
                                 {
                                     uint64_t data = 0;
                                     if (!aStrictReader.ReadBits(data, sizeof(ClientOpcode) * 8) || data >= kClientOpcodeMax) [[unlikely]]
                                         return false;

                                     message = s_clientMessageExtractor[static_cast<ClientOpcode>(data)](aStrictReader);
                                     return message != nullptr;
                                 });
    if (!ok)
        return {nullptr};
    return message;
}
