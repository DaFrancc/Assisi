/* Copyright (c) 2025 Francisco Vivas Puerto (aka "DaFrancc"). */

#include <Assisi/NetSync/NetSession.hpp>

#include <Assisi/Core/Assert.hpp>
#include <Assisi/Core/Format.hpp>
#include <Assisi/Core/Logger.hpp>
#include <Assisi/NetSync/NetComponents.hpp>
#include <Assisi/NetSync/NetworkConfig.hpp>

#include <expected>
#include <format>
#include <memory>
#include <utility>

namespace Assisi::NetSync
{
namespace
{
constexpr const char *kDirectConnectionsOff =
    "direct connections are turned off for this game (allowDirectConnections in config/network.json)";
} // namespace

NetSession::NetSession(ECS::Scene &scene, Physics::PhysicsWorld *physics, ReplicationConfig config)
    : _scene(scene), _physics(physics), _config(std::move(config))
{
    // The game's never-replicate list, taken here rather than inside the server:
    // the server takes its whole configuration as a value, so a test can set the
    // list without a filesystem, and the layer that owns the session is the one
    // that knows where the game's policy comes from.
    //
    // Only when the caller has not already supplied one — an explicitly
    // configured session (every test, and any embedder with its own policy
    // source) must not have the loaded network config silently override it.
    if (_config.neverReplicate.empty())
        _config.neverReplicate = NeverReplicate();

    // Same terms, same reason: only when the caller has left it at the default.
    if (_config.relevancy.provider == RelevancyConfig::Provider::All)
        _config.relevancy = Relevancy();
    if (_config.ownership == OwnershipConfig{})
    {
        _config.ownership = Ownership();
    }
}

NetSession::~NetSession() { Disconnect(); }

bool NetSession::EnsureTransport()
{
    if (_transport)
    {
        return true;
    }
    std::expected<std::unique_ptr<Net::NetTransport>, Net::NetTransportError> created = Net::NetTransport::Create();
    if (!created)
    {
        _lastError = Core::Format("could not start networking: {}", Net::ToString(created.error()));
        Core::Log::Error("NetSession: {}", _lastError);
        return false;
    }
    _transport = std::move(*created);
    return true;
}

bool NetSession::Host(std::uint16_t port, LevelIdentity level, SessionAccess access)
{
    Disconnect();
    _lastEnd = SessionEnd::None;
    _lastRefusal.reset();
    if (!AllowDirectConnections())
    {
        _lastError = kDirectConnectionsOff;
        Core::Log::Error("NetSession: not hosting - {}", _lastError);
        return false;
    }
    if (!EnsureTransport())
    {
        return false;
    }

    if (!_transport->Listen(port))
    {
        _lastError = Core::Format("could not listen on port {}: {}", port, _transport->LastError());
        Core::Log::Error("NetSession: {}", _lastError);
        _transport.reset();
        return false;
    }

    _server = std::make_unique<ReplicationServer>(*_transport, _scene, _physics, _config);
    _server->SetDespawner(_despawner);
    // Before any connection can arrive, since it is carried in every hello and
    // decides who gets one.
    _server->SetLevelIdentity(std::move(level));
    _server->SetAccess(std::move(access));
    _role = SessionRole::Host;
    _lastError.clear();
    Core::Log::Info("NetSession: hosting on port {} (snapshots at {} Hz, level '{}').", BoundPort(),
                    _server->Config().snapshotHz,
                    _server->Level().path.empty() ? "<none>" : _server->Level().path);
    return true;
}

std::uint16_t NetSession::BoundPort() const { return _server && _transport ? _transport->ListenPort() : 0; }

bool NetSession::Join(std::string_view address, std::uint16_t port, bool deferHandshake, std::string_view secret)
{
    Disconnect();
    _lastEnd = SessionEnd::None;
    _lastRefusal.reset();
    if (!AllowDirectConnections())
    {
        _lastError = kDirectConnectionsOff;
        Core::Log::Error("NetSession: not joining - {}", _lastError);
        return false;
    }
    if (!EnsureTransport())
    {
        return false;
    }

    _connection = _transport->Connect(address, port);
    if (_connection == Net::InvalidConnection)
    {
        _lastError = Core::Format("could not connect to {}:{}: {}", address, port, _transport->LastError());
        Core::Log::Error("NetSession: {}", _lastError);
        _transport.reset();
        return false;
    }

    _client = std::make_unique<ReplicationClient>(*_transport, _scene, _connection, _physics, secret);
    // Before the first Poll: a hello that arrives and is answered immediately
    // cannot be un-answered.
    _client->SetDeferHandshake(deferHandshake);
    _clock = std::make_unique<NetClock>(_config.tickRateHz);
    _role  = SessionRole::Client;
    _lastError.clear();
    Core::Log::Info("NetSession: connecting to {}:{}...", address, port);
    return true;
}

bool NetSession::IsAwaitingLevel() const { return _client && _client->IsAwaitingLevel(); }

const ServerHello *NetSession::Handshake() const { return _client ? &_client->Handshake() : nullptr; }

void NetSession::ConfirmLevelReady()
{
    if (_client)
        _client->ConfirmLevelReady();
}

void NetSession::SetContentSetHash(std::uint64_t hash)
{
    if (_server)
        _server->SetContentSetHash(hash);
    if (_client)
        _client->SetContentSetHash(hash);
}

bool NetSession::HasContentSetHash() const
{
    if (_server)
        return _server->HasContentSetHash();
    if (_client)
        return _client->HasContentSetHash();
    return true; // offline: there is no handshake to gate
}

void NetSession::AbortJoin(std::string reason)
{
    _lastError = reason;
    if (_client)
        _client->AbortJoin(std::move(reason));
}

void NetSession::Disconnect()
{
    if (_client)
    {
        // A client's mirrored entities belong to the session, not the scene:
        // leaving them behind would strand a frozen copy of someone else's
        // world in a scene the player is still looking at.
        _client->Reset();
        _scene.FlushDestroyed();
    }
    if (_server && _transport)
    {
        // Without lingering, so the close goes out now rather than after a
        // flush the transport's destruction below would cut short; whatever a
        // client was still to be sent no longer matters.
        for (const Net::ConnectionId client : _clients)
        {
            _transport->Close(client, /*linger=*/ false, kCloseHostLeft);
        }
    }

    // Order matters — both halves hold a reference to the transport.
    _client.reset();
    _server.reset();
    _clock.reset();
    _transport.reset();

    _clients.clear();
    _connection = Net::InvalidConnection;
    _role       = SessionRole::Offline;
    _clientConnected = false;
    _inputBuffer.Clear();
}

SessionEnd NetSession::EndOf(const Net::NetEvent &event) const
{
    if (_client && _client->Refusal().has_value())
    {
        return SessionEnd::Refused;
    }
    if (!_clientConnected)
    {
        return SessionEnd::Unreachable;
    }
    return event.closeReason == kCloseHostLeft ? SessionEnd::HostLeft : SessionEnd::ConnectionLost;
}

void NetSession::CloseRefused()
{
    for (const Net::ConnectionId refused : _server->TakeRefused())
    {
        // Lingering, so the Reject already sent arrives ahead of the close.
        _server->RemoveConnection(refused);
        std::erase(_clients, refused);
        _transport->Close(refused, /*linger=*/ true, kCloseRefused);
    }
}

void NetSession::Poll()
{
    if (!_transport)
        return;

    _transport->Poll(_events);
    for (const Net::NetEvent &event : _events)
    {
        switch (event.type)
        {
        case Net::NetEvent::Type::Connected:
            if (_server)
            {
                _clients.push_back(event.connection);
                _server->AddConnection(event.connection);
                Core::Log::Info("NetSession: client {} connected ({} total).", event.connection, _clients.size());
            }
            else if (_client && event.connection == _connection)
            {
                _clientConnected = true;
            }
            break;

        case Net::NetEvent::Type::Disconnected:
            if (_server)
            {
                _server->RemoveConnection(event.connection);
                std::erase(_clients, event.connection);
                Core::Log::Info("NetSession: client {} disconnected: {} ({} left).", event.connection,
                                event.closeDebug, _clients.size());
            }
            else if (_client && event.connection == _connection)
            {
                _lastEnd = EndOf(event);
                _lastRefusal = _client->Refusal();
                if (!_client->RejectMessage().empty())
                {
                    _lastError = _client->RejectMessage();
                }
                else
                {
                    _lastError = event.closeDebug.empty() ? "connection closed by the host" : event.closeDebug;
                }
                Core::Log::Warn("NetSession: lost the host connection: {}", _lastError);
                // Tear down rather than sit in a half-dead state. v1's reconnect
                // is a full rejoin, so there is nothing here worth preserving.
                Disconnect();
                return;
            }
            break;

        case Net::NetEvent::Type::Message:
            if (_server)
                _server->HandleMessage(event.connection, event.payload);
            else if (_client)
                _client->HandleMessage(event.payload);
            break;
        }
    }
    if (_server)
    {
        CloseRefused();
    }
}

std::uint64_t NetSession::BeginStep(std::uint64_t localTick)
{
    _simTick = localTick;
    _stepBegun = true;

    if (!_client || !_client->IsSynchronized())
        return _simTick;

    _clock->Tick();

    // Until a snapshot arrives the feedback is empty, and a clock started from it
    // would be at the host's first tick rather than the one the host is on.
    if (_client->SnapshotsApplied() > 0)
    {
        Net::ConnectionStats transportStats;
        const std::int32_t pingMs =
            _transport->GetConnectionStats(_connection, transportStats) ? transportStats.pingMs : 0;
        _clock->OnSnapshot(_client->Feedback(), pingMs);
    }

    // The clock's tick, not the local one: the whole job of the clock is to run
    // far enough ahead that this step's command lands just before the server
    // steps the same tick, and the step is that tick on both machines.
    _simTick = _clock->CommandTick();
    return _simTick;
}

void NetSession::Tick(const InputCommand *localInput)
{
    ASSISI_ASSERT(_stepBegun, "NetSession::Tick without BeginStep: the step has no tick");
    _stepBegun = false;

    if (_server)
    {
        _server->Tick(_simTick);
        return;
    }

    if (!_client || !_client->IsSynchronized())
        return;

    InputCommand command = localInput != nullptr ? *localInput : InputCommand{};
    command.tick         = _simTick;
    _client->RecordStep(command);
    _inputBuffer.Push(command);
    _client->SendInput(_inputBuffer);
}

void NetSession::AfterPhysicsStep()
{
    if (_client)
        _client->EnforceSleep();
}

bool NetSession::SendIntent(const void *intent, std::type_index type)
{
    if (_server)
    {
        _server->SubmitLocalIntent(intent, type);
        return true;
    }
    if (!_client)
    {
        return false;
    }
    const Core::Reflect::MessageRegistry &registry = Core::Reflect::MessageRegistry::Instance();
    const Core::Reflect::MessageMeta *meta = registry.ById(registry.IdOf(type));
    if (meta == nullptr)
    {
        return false;
    }
    // Stamped with the *clock's* command tick, not the local sim tick, for the
    // same reason input is: the clock's whole job is to run far enough ahead
    // that this lands just before the server simulates it.
    return _client->SendIntentBytes(intent, type, _clock ? _clock->CommandTick() : _simTick,
                                    meta->reliability == Core::Reflect::MessageReliability::Reliable);
}

void NetSession::Deliver(Core::EventQueue &events)
{
    if (_server)
    {
        _server->Deliver(events);
    }
    else if (_client)
    {
        _client->Deliver(events);
    }
}

void NetSession::SmoothView(float dt)
{
    // A host is at server time by definition — it *is* the server — so there is
    // nothing to smooth and nothing to delay.
    if (!_client || !_client->IsSynchronized() || !_clock)
        return;

    _client->SmoothView(_client->RenderTimeFor(static_cast<double>(_clock->EstimatedServerTick())), dt);
}

void NetSession::RequestKeyframe()
{
    if (_client)
        _client->RequestKeyframe();
}

const InputCommand *NetSession::ConsumeInput(Net::ConnectionId client, std::uint64_t tick)
{
    return _server ? _server->ConsumeInput(client, tick) : nullptr;
}

ClientId NetSession::LocalClientId() const
{
    if (_server)
        return HostClientId;
    if (_client)
        return _client->LocalClientId();
    return InvalidClientId;
}

void NetSession::SetControl(ECS::Entity entity, ClientId client, bool despawnOnDisconnect)
{
    if (_server)
        _server->SetControl(entity, client, despawnOnDisconnect);
}

void NetSession::ClearControl(ECS::Entity entity)
{
    if (_server)
        _server->ClearControl(entity);
}

ClientId NetSession::ControllerOf(ECS::Entity entity) const
{
    if (const ControlledBy *claim = const_cast<ECS::Scene &>(_scene).Get<ControlledBy>(entity))
        return ClientId{claim->client};
    return InvalidClientId;
}

bool NetSession::ControlsEntity(ECS::Entity entity) const
{
    const ClientId local = LocalClientId();
    return local.IsValid() && ControllerOf(entity) == local;
}

ClientId NetSession::ClientIdOf(Net::ConnectionId client) const
{
    return _server ? _server->ClientIdOf(client) : InvalidClientId;
}

double NetSession::TimeScale() const
{
    if (!_client || !_clock || !_clock->HasFeedback())
        return 1.0;
    return _clock->Rate();
}

std::vector<ReadyClient> NetSession::ReadyClients() const
{
    return _server ? _server->ReadyClients() : std::vector<ReadyClient>{};
}

void NetSession::SetDespawner(Despawner despawner)
{
    _despawner = std::move(despawner);
    if (_server)
        _server->SetDespawner(_despawner);
}

std::string NetSession::StatusText() const
{
    switch (_role)
    {
    case SessionRole::Offline:
        return _lastError.empty() ? "Offline" : Core::Format("Offline - {}", _lastError);

    case SessionRole::Host:
        return Core::Format("Hosting - {} client{}", _clients.size(), _clients.size() == 1 ? "" : "s");

    case SessionRole::Client:
        if (!_client->RejectMessage().empty())
            return Core::Format("Rejected - {}", _client->RejectMessage());
        if (_client->IsAwaitingLevel())
            return Core::Format("Loading the host's level ({})...", _client->Handshake().level.path);
        if (!_client->IsSynchronized())
            return "Connecting...";
        if (!_client->IsWorldComplete())
            return Core::Format("Joining - {} entities so far", _client->ReplicatedEntityCount());
        return Core::Format("Connected - {} entities", _client->ReplicatedEntityCount());
    }
    return "Offline";
}

SessionStats NetSession::Stats() const
{
    SessionStats stats;
    stats.role = _role;

    if (_server)
    {
        stats.clientCount = _clients.size();
        for (const Net::ConnectionId client : _clients)
        {
            if (const ConnectionDiagnostics *diagnostics = _server->Diagnostics(client))
            {
                stats.snapshotsSent += diagnostics->snapshotsSent;
                stats.bytesSent += diagnostics->bytesSent;
                // Worst case across clients, like the ping below: a mean hides
                // the one connection that is actually struggling.
                stats.dirtyBacklog  = std::max(stats.dirtyBacklog, diagnostics->dirtyBacklog);
                stats.keyframeSweeps = std::max(stats.keyframeSweeps, diagnostics->keyframeSweeps);

                // Worst case for the gauges, totals for the counters: "how big
                // is the biggest set" and "how much churn has there been" are
                // different questions and only one of them sums.
                stats.relevantEntities = std::max(stats.relevantEntities, diagnostics->relevantEntities);
                stats.eventsHeld       = std::max(stats.eventsHeld, diagnostics->eventsHeld);
                stats.relevancyEnters += diagnostics->relevancyEnters;
                stats.relevancyExits += diagnostics->relevancyExits;
                stats.intentsAccepted += diagnostics->intentsAccepted;
                stats.intentsRejected += diagnostics->intentsWrongWay + diagnostics->intentsNotYours +
                                         diagnostics->intentsMalformed;
                stats.intentsRateLimited += diagnostics->intentsRateLimited;
                stats.intentsStale += diagnostics->intentsStale;
                stats.eventsSent += diagnostics->eventsSent;
                stats.announcementsSent += diagnostics->announcementsSent;
                stats.eventsEvicted += diagnostics->eventsEvicted;
            }
            Net::ConnectionStats transportStats;
            if (_transport->GetConnectionStats(client, transportStats))
            {
                // Worst case across clients, not an average: a mean hides the
                // one player having a bad time, which is the only one worth
                // knowing about.
                stats.pingMs = std::max(stats.pingMs, transportStats.pingMs);
                stats.outBytesPerSec += transportStats.outBytesPerSec;
                stats.inBytesPerSec += transportStats.inBytesPerSec;
            }
        }

        for (auto [entity, replicated] : _scene.Query<Replicated>())
        {
            (void)entity;
            (void)replicated;
            ++stats.replicatedEntities;
        }

        // The host's own intents have no connection to be counted against, so
        // they would otherwise be the one traffic nobody could see.
        const ConnectionDiagnostics &host = _server->HostDiagnostics();
        stats.intentsAccepted += host.intentsAccepted;
        stats.intentsRejected += host.intentsWrongWay + host.intentsNotYours + host.intentsMalformed;
    }
    else if (_client)
    {
        stats.synchronized      = _client->IsSynchronized();
        stats.worldComplete     = _client->IsWorldComplete();
        stats.snapshotsApplied  = _client->SnapshotsApplied();
        stats.snapshotsRejected = _client->SnapshotsRejected();
        stats.serverTick        = _client->LastAppliedTick();
        stats.inputBufferDepth  = _client->Feedback().inputBufferDepth;
        stats.replicatedEntities = _client->ReplicatedEntityCount();

        const ReplicationClient::CorrectionStats &corrections = _client->Corrections();
        stats.correctionsApplied = corrections.applied;
        stats.correctionBytes    = corrections.bytesApplied;
        stats.divergenceMean     = corrections.divergenceMean();
        stats.divergenceMax      = corrections.divergenceMax;
        stats.predictionsKept     = corrections.predictionsKept;
        stats.predictionsReplayed = corrections.predictionsReplayed;
        stats.hardSnaps           = corrections.hardSnaps;
        stats.syncTestReplays     = _client->SyncTestResults().replays;
        stats.syncTestDifferences = _client->SyncTestResults().differences;
        stats.mirrorsResurrected = _client->MirrorsResurrected();
        stats.eventsReceived     = _client->EventsReceived();
        stats.eventsHeld         = static_cast<std::uint32_t>(_client->DeferredAnnouncementCount());
        if (_clock)
        {
            stats.clockCorrections = _clock->CorrectionCount();
            stats.clockLead        = _clock->Lead();
            stats.clockRate        = static_cast<float>(_clock->Rate());
        }

        Net::ConnectionStats transportStats;
        if (_transport->GetConnectionStats(_connection, transportStats))
        {
            stats.pingMs           = transportStats.pingMs;
            stats.connectionQuality = transportStats.connectionQualityLocal;
            stats.inBytesPerSec    = transportStats.inBytesPerSec;
            stats.outBytesPerSec   = transportStats.outBytesPerSec;
        }
    }

    return stats;
}

} // namespace Assisi::NetSync
