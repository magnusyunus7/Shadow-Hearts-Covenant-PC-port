#pragma once

#include "ps2x/iop/iop_types.h"

#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace ps2x::iop
{
    class IopHost;
}

namespace ps2x::iop::detail
{
    struct IopCpuState;
    class IopKernel;
    class IopMemory;

    class IopGuestExecutor
    {
    public:
        virtual ~IopGuestExecutor() = default;

        [[nodiscard]] virtual uint32_t executeGuestFunction(uint32_t address,
                                                            uint32_t a0,
                                                            uint32_t a1,
                                                            uint32_t a2,
                                                            uint32_t a3,
                                                            uint32_t gp) = 0;
        [[nodiscard]] virtual uint32_t executeGuestFunctionWithBudget(uint32_t address,
                                                                      uint32_t a0,
                                                                      uint32_t a1,
                                                                      uint32_t a2,
                                                                      uint32_t a3,
                                                                      uint32_t gp,
                                                                      uint32_t instructionBudget)
        {
            return executeGuestFunction(address, a0, a1, a2, a3, gp);
        }
    };

    class IopRpcBridge
    {
    public:
        IopRpcBridge(IopHost &host, IopMemory &memory, IopKernel &kernel) noexcept;

        void reset();
        [[nodiscard]] bool dispatchSifManImport(uint16_t ordinal, IopCpuState &cpu);
        [[nodiscard]] bool dispatchSifCmdImport(uint16_t ordinal, IopCpuState &cpu);
        [[nodiscard]] RpcResult handleRpc(const RpcRequest &request, IopGuestExecutor &executor);
        // Deliver an EE->IOP SIF command packet to the handler an IOP module registered with
        // sifcmd sceSifAddCmdHandler. Returns false if no handler is registered for the id.
        [[nodiscard]] bool deliverEeCommand(uint32_t commandId,
                                            const void *packet,
                                            size_t packetSize,
                                            IopGuestExecutor &executor);
        void onSifTransfer(const SifTransfer &transfer);
        void removeServersInRange(uint32_t base, uint32_t size);

        [[nodiscard]] bool hasServer(uint32_t sid) const noexcept;
        [[nodiscard]] size_t serverCount() const noexcept { return m_servers.size(); }

    private:
        struct RpcServer
        {
            uint32_t sid = 0;
            uint32_t serverData = 0;
            uint32_t function = 0;
            uint32_t gp = 0;
            uint32_t buffer = 0;
            uint32_t callback = 0;
            uint32_t callbackBuffer = 0;
            uint32_t queue = 0;
        };

        struct CmdHandler
        {
            uint32_t function = 0;
            uint32_t data = 0;
            uint32_t gp = 0;
        };

        IopHost &m_host;
        IopMemory &m_memory;
        IopKernel &m_kernel;
        std::unordered_map<uint32_t, RpcServer> m_servers;
        std::unordered_map<uint32_t, CmdHandler> m_cmdHandlers;
        // Guest handler tables set with sceSifSetCmdBuffer / sceSifSetSysCmdBuffer. Real sifcmd
        // stores {handler, data} pairs in these arrays and some modules (e.g. Nautilus IOPUTY)
        // read them back directly, so AddCmdHandler must write through to guest memory.
        uint32_t m_userCmdTable = 0u;
        uint32_t m_userCmdTableSize = 0u;
        uint32_t m_sysCmdTable = 0u;
        uint32_t m_sysCmdTableSize = 0u;
        void writeGuestCmdEntry(uint32_t cid, uint32_t function, uint32_t data);
        uint32_t m_cmdPacketBuffer = 0u;
        uint32_t m_nextDmaId = 1u;
        bool m_sifInitialized = false;
    };
}
