// The adapters of this system: its HTTP client against a server on this machine, and the real
// place for secrets.
#include "loopback_server.hpp"
#include "../adapters/platform.hpp"
#include "../private_file.hpp"
#include "service_fakes.hpp"
#ifdef _WIN32
#include <windows.h>
#endif
#if defined(__linux__) && !defined(__ANDROID__) && !defined(XSIME_TEST_JAVA)
#define XSIME_TEST_LIBSECRET
// Its parts for whoever speaks to the service directly.
#define SECRET_API_SUBJECT_TO_CHANGE
#include <libsecret/secret.h>
#endif

namespace xsime::service::testing {
namespace {
using Client = LoopbackServer::Client;

const CancelToken kNever;

HttpRequest Get(const std::string& url) {
    HttpRequest request;
    request.url = url;
    request.headers = {{"Accept", "application/json"}};
    return request;
}
std::string Whole(const std::string& head, const std::string& body) { return "HTTP/1.1 " + head + "\r\nContent-Length: " + std::to_string(body.size()) + "\r\n\r\n" + body; }
/// How `work` ended: "done", "network" or "cancelled".
std::string Ending(const std::function<void()>& work) {
    try {
        work();
    } catch (const NetworkError&) {
        return "network";
    } catch (const CancelledError&) {
        return "cancelled";
    }
    return "done";
}
double Took(const std::function<void()>& work) {
    const auto start = std::chrono::steady_clock::now();
    work();
    return std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
}
} // namespace

TEST(platform, RequestsAndAnswers) {
    std::mutex mutex;
    std::vector<std::string> seen;
    LoopbackServer server([&](Client& client) {
        for (std::string request; !(request = client.Request()).empty();) {
            {
                const std::lock_guard<std::mutex> lock(mutex);
                seen.push_back(request);
            }
            const bool is_post = request.rfind("POST", 0) == 0;
            if (!client.Say(is_post ? Whole("403 Forbidden", "{\"no\":\"不行\"}") : Whole("200 OK\r\nSet-Cookie: a=b", "{}"))) return;
        }
    });
    const auto transport = platform::MakeTransport();
    const auto good = transport->Send(Get(server.Address("/api/x?after=1%2B2&b")));
    CHECK_EQ(good.status, 200);
    CHECK_EQ(good.body, "{}");
    auto post = Get(server.Address("/api/y"));
    post.method = "POST";
    post.headers.push_back({"Content-Type", "application/json"});
    post.headers.push_back({"Authorization", "Bearer at-1"});
    post.body = std::string(200'000, 'x') + "字";
    const auto refused = transport->Send(post);
    CHECK_EQ(refused.status, 403);
    CHECK_EQ(refused.body, "{\"no\":\"不行\"}");
    // With no body at all, as for signing out.
    post.body.clear();
    CHECK_EQ(transport->Send(post).status, 403);

    const std::lock_guard<std::mutex> lock(mutex);
    REQUIRE(seen.size() == 3);
    const auto has = [&](std::size_t index, const char* text) { return seen[index].find(text) != std::string::npos; };
    CHECK(seen[0].rfind("GET /api/x?after=1%2B2&b HTTP/1.1\r\n", 0) == 0);
    CHECK(has(0, "\r\nAccept: application/json\r\n"));
    CHECK(seen[1].rfind("POST /api/y HTTP/1.1\r\n", 0) == 0);
    CHECK(has(1, "\r\nAuthorization: Bearer at-1\r\n") && has(1, "\r\nContent-Type: application/json\r\n") && has(1, "xxx字"));
    CHECK(has(2, "\r\nContent-Length: 0\r\n"));
    for (std::size_t index = 0; index < 3; ++index) CHECK_MSG(!has(index, "Cookie") && !has(index, "Expect"), "nothing of its own");
    CHECK_EQ_MSG(server.clients(), 1, "the connection is used again");
}

/// A token must not follow to wherever a server points.
TEST(platform, ARedirectIsNotFollowed) {
    LoopbackServer other([](Client& client) { client.Request(); });
    LoopbackServer server([&](Client& client) {
        client.Request();
        client.Say(Whole("302 Found\r\nLocation: " + other.Address(), ""));
    });
    CHECK_EQ(platform::MakeTransport()->Send(Get(server.Address())).status, 302);
    CHECK_EQ(other.clients(), 0);
}

/// The pieces of a stream come as they are sent, the status before the first of them.
TEST(platform, AStreamComesInPieces) {
    std::atomic<int> heard{-1};
    LoopbackServer server([&](Client& client) {
        client.Request();
        client.Say("HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nTransfer-Encoding: chunked\r\n\r\n");
        CHECK(Eventually([&] { return heard == 0; }));
        for (int count = 1; count <= 3; ++count) {
            client.Say("6\r\ndata" + std::to_string(count) + "\n\r\n");
            CHECK(Eventually([&] { return heard == count; }));
        }
        client.Say("0\r\n\r\n");
    });
    std::string text;
    platform::MakeTransport()->Stream(
        Get(server.Address()),
        [&](int status) {
            CHECK_EQ(status, 200);
            heard = 0;
            return true;
        },
        [&](std::string_view data) {
            text.append(data);
            heard = static_cast<int>(text.size() / 6);
            return true;
        },
        kNever);
    CHECK_EQ(text, "data1\ndata2\ndata3\n");
}

/// Whoever receives may have enough at any point, and that is no failure.
TEST(platform, AnAnswerCanBeEnded) {
    LoopbackServer server([](Client& client) {
        client.Request();
        client.Say("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nfirst\r\n");
        client.AwaitEnd();
    });
    const auto transport = platform::MakeTransport();
    for (const bool at_once : {true, false}) {
        int pieces = 0;
        const auto end = Ending([&] {
            transport->Stream(
                Get(server.Address()), [&](int) { return !at_once; },
                [&](std::string_view) {
                    ++pieces;
                    return false;
                },
                kNever);
        });
        CHECK_EQ(end, "done");
        CHECK_EQ(pieces, at_once ? 0 : 1);
    }
}

TEST(platform, WhatEndsBadlyIsAFailure) {
    const auto transport = platform::MakeTransport();
    std::string nobody;
    {
        LoopbackServer gone([](Client&) {});
        nobody = gone.Address();
    }
    CHECK_EQ(Ending([&] { transport->Send(Get(nobody)); }), "network");
    for (const char* answer : {"", "HTTP/1.1 200 OK\r\nContent-Length: 10\r\n\r\nhalf", "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nfirst\r\n", "nonsense\r\n\r\n"}) {
        LoopbackServer server([&](Client& client) {
            client.Request();
            client.Say(answer);
        });
        CHECK_EQ_MSG(Ending([&] { transport->Send(Get(server.Address())); }), "network", Json(answer).dump());
    }
    CHECK_EQ_MSG(Ending([&] { transport->Send(Get("file:///etc/passwd")); }), "network", "HTTP alone");
}

TEST(platform, SilenceEndsARequest) {
    LoopbackServer silent([](Client& client) {
        client.Request();
        client.Say("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n");
        // For longer than the time without a byte, but never silent that long.
        for (int count = 0; count < 6; ++count) {
            client.Say("1\r\n.\r\n");
            Sleep(0.4);
        }
        client.AwaitEnd();
    });
    auto request = Get(silent.Address());
    request.idle_timeout = 1.5;
    std::string text;
    const auto receive = [&](std::string_view data) {
        text.append(data);
        return true;
    };
    const auto transport = platform::MakeTransport();
    const double time = Took([&] { CHECK_EQ(Ending([&] { transport->Stream(request, [](int) { return true; }, receive, kNever); }), "network"); });
    CHECK_EQ(text, "......");
    CHECK_MSG(time > 3 && time < 3 + 5 * Patience(), std::to_string(time));

    // And all of it together where there is a limit.
    request.total_timeout = 1;
    const double shorter = Took([&] { CHECK_EQ(Ending([&] { transport->Stream(request, [](int) { return true; }, receive, kNever); }), "network"); });
    CHECK_MSG(shorter > 0.9 && shorter < 2 + 5 * Patience(), std::to_string(shorter));
}

TEST(platform, CallingOffEndsARequestAtOnce) {
    std::atomic<int> requests{0};
    LoopbackServer server([&](Client& client) {
        client.Request();
        // Before the answer, and in the middle of it.
        if (++requests > 1) client.Say("HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\n\r\n5\r\nfirst\r\n");
        client.AwaitEnd();
    });
    const auto transport = platform::MakeTransport();
#if defined(XSIME_TEST_JAVA) && !defined(__ANDROID__)
    // The Java of a computer waits for the next piece before it closes a connection.
    constexpr int kRounds = 1;
#else
    constexpr int kRounds = 3;
#endif
    for (int round = 1; round <= kRounds; ++round) {
        CancelSource source;
        auto work = std::async(std::launch::async, [&] { return Ending([&] { transport->Send(Get(server.Address()), source.token()); }); });
        EVENTUALLY(requests == round);
        Sleep(0.1);
        const double time = Took([&] {
            source.Cancel();
            CHECK_EQ(work.get(), "cancelled");
        });
        CHECK_MSG(time < 0.4 * Patience(), std::to_string(time));
    }
    CancelSource before;
    before.Cancel();
    CHECK_EQ(Ending([&] { transport->Send(Get(server.Address()), before.token()); }), "cancelled");
    CHECK_EQ_MSG(requests.load(), kRounds, "nothing was sent");
}

TEST(platform, ManyRequestsAtOnce) {
    LoopbackServer server([](Client& client) {
        for (std::string request; !(request = client.Request()).empty();) {
            const auto path = request.substr(4, request.find(' ', 4) - 4);
            if (!client.Say(Whole("200 OK", path))) return;
        }
    });
    const auto transport = platform::MakeTransport();
    std::vector<std::future<void>> all;
    for (int thread = 0; thread < 8; ++thread)
        all.push_back(std::async(std::launch::async, [&, thread] {
            for (int round = 0; round < 20; ++round) {
                const auto path = "/" + std::to_string(thread) + "-" + std::to_string(round);
                CHECK_EQ(transport->Send(Get(server.Address(path))).body, path);
            }
        }));
    for (auto& one : all) one.get();
}

TEST(platform, Secrets) {
#if !defined(_WIN32) && !defined(XSIME_TEST_JAVA)
    // It would be the keyring of whoever builds this. The test's own session says so.
    if (Environment("XSIME_TEST_SECRET_SERVICE").empty()) throw Skipped{"no Secret Service of its own"};
#endif
    const TemporaryFolder folder;
    const auto store = platform::MakeSecretStore(folder / "secrets"), other = platform::MakeSecretStore(folder / "secrets");
    CHECK(!store->Read("one"));
    store->Delete("one");
    // Longer than an item of the Windows Credential Manager may be.
    const Bytes large = "{\"名字\":\"" + Bytes(40'000, 'x') + "\"}";
    store->Write("one", large);
    store->Write("two", "{}");
    CHECK(other->Read("one") == large);
    store->Write("one", "{\"a\":1}");
    CHECK(other->Read("one") == Bytes("{\"a\":1}"));
    const auto device = platform::MakeDeviceSecretStore(store);
    CHECK(!device->Read());
    device->Write("keys");
    CHECK(platform::MakeDeviceSecretStore(other)->Read() == Bytes("keys"));
    for (const char* key : {"one", "two"}) {
        other->Delete(key);
        CHECK(!store->Read(key));
    }
    CHECK(device->Read() == Bytes("keys"));
    device->Delete();
    CHECK(!device->Read());
#if defined(_WIN32) || defined(__ANDROID__)
    store->Write("one", "a secret");
    for (const auto& file : std::filesystem::directory_iterator(folder / "secrets")) {
        CHECK(ReadPrivateFile(file.path()).value_or("a secret").find("a secret") == Bytes::npos);
        // Damaged: nobody can open it again. It is as if there were none, and a new one takes its place.
        WritePrivateFile(file.path(), "damaged");
        CHECK(!store->Read("one"));
        CHECK_MSG(ReadPrivateFile(file.path()) == Bytes("damaged"), "reading deletes nothing");
    }
    store->Write("one", "a new one");
    CHECK(store->Read("one") == Bytes("a new one"));
#endif
}

#ifdef _WIN32
namespace {
/// As `secrets_windows.cpp` puts a file together.
Bytes SecretFile(const Bytes& machine, const Bytes& sealed) {
    std::uint64_t sum = 0xcbf29ce484222325;
    for (const char byte : machine + sealed) sum = (sum ^ static_cast<std::uint8_t>(byte)) * 0x100000001b3;
    Bytes out = "XSIMESEC";
    for (int shift = 56; shift >= 0; shift -= 8) out.push_back(static_cast<char>(sum >> shift));
    return out + machine + sealed;
}
} // namespace

/// Windows does not say whether what it does not open now will open later. The file does.
TEST(platform, SecretsThatWindowsDoesNotOpen) {
    const TemporaryFolder folder;
    const auto store = platform::MakeSecretStore(folder / "secrets");
    store->Write("one", "a secret");
    const auto file = folder / "secrets" / "one.bin";
    const Bytes stored = *ReadPrivateFile(file), sealed = stored.substr(48);
    CHECK(stored == SecretFile(platform::MachineId(), sealed));
    // Whole, and from this machine: Windows refuses it.
    WritePrivateFile(file, SecretFile(platform::MachineId(), "nothing that Windows made"));
    const auto read = [&] {
        try {
            store->Read("one");
        } catch (const SealedError&) {
            return "sealed";
        } catch (const SystemError&) {
            return "not now";
        }
        return "read";
    };
    CHECK_EQ(std::string(read()), "sealed");
    // Another program has it open. That says nothing of what is in it.
    {
        const HANDLE other = CreateFileW(file.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        REQUIRE(other != INVALID_HANDLE_VALUE);
        CHECK_EQ(std::string(read()), "not now");
        CloseHandle(other);
    }
    // Written while the machine had no name: nobody can tell.
    WritePrivateFile(file, SecretFile(Bytes(32, '\0'), "nothing that Windows made"));
    CHECK_EQ(std::string(read()), "not now");
    // From another machine: never.
    const Bytes foreign = SecretFile(Bytes(32, 'x'), "nothing that Windows made here");
    WritePrivateFile(file, foreign);
    CHECK(!store->Read("one"));
    CHECK(ReadPrivateFile(file) == foreign);
    // One that opens is good wherever it was written.
    WritePrivateFile(file, SecretFile(Bytes(32, 'x'), sealed));
    CHECK(store->Read("one") == Bytes("a secret"));
    // It is still there, so nobody is told that it is gone.
    const auto place = folder / "secrets" / "two.bin";
    std::filesystem::create_directories(place / "in it");
    bool is_refused = false;
    try {
        store->Delete("two");
    } catch (const SystemError&) {
        is_refused = true;
    }
    CHECK(is_refused);
}
#endif

#ifdef XSIME_TEST_LIBSECRET
namespace {
/// Locks the keyring of the test's own session, or opens it with the password it was made with.
class Keyring {
  public:
    Keyring() : service_(secret_service_get_sync(SECRET_SERVICE_OPEN_SESSION, nullptr, nullptr)), collection_(secret_collection_for_alias_sync(service_, SECRET_COLLECTION_DEFAULT, SECRET_COLLECTION_NONE, nullptr, nullptr)) {}
    ~Keyring() {
        g_object_unref(collection_);
        g_object_unref(service_);
    }
    Keyring(const Keyring&) = delete;
    Keyring& operator=(const Keyring&) = delete;
    bool Lock() const {
        GList* all = g_list_prepend(nullptr, collection_);
        const gint count = secret_service_lock_sync(service_, all, nullptr, nullptr, nullptr);
        g_list_free(all);
        return count == 1;
    }
    bool Open() const {
        SecretValue* password = secret_value_new("test", -1, "text/plain");
        GVariant* answer = g_dbus_proxy_call_sync(G_DBUS_PROXY(service_), "org.gnome.keyring.InternalUnsupportedGuiltRiddenInterface.UnlockWithMasterPassword",
                                                  g_variant_new("(o@(oayays))", g_dbus_proxy_get_object_path(G_DBUS_PROXY(collection_)), secret_service_encode_dbus_secret(service_, password)),
                                                  G_DBUS_CALL_FLAGS_NONE, -1, nullptr, nullptr);
        secret_value_unref(password);
        if (!answer) return false;
        g_variant_unref(answer);
        return true;
    }

  private:
    SecretService* const service_;
    SecretCollection* const collection_;
};
} // namespace

/// Nobody answers the question for the password here, so it ends as when the user closes it.
TEST(platform, AKeyringThatStaysLocked) {
    if (std::getenv("XSIME_TEST_SECRET_SERVICE") == nullptr) throw Skipped{"no Secret Service of its own"};
    const auto store = platform::MakeSecretStore({});
    const auto device = platform::MakeDeviceSecretStore(store);
    store->Write("locked", "{\"a\":1}");
    device->Write("keys");
    const Keyring keyring;
    REQUIRE(keyring.Lock());
    const auto is_refused = [](const std::function<void()>& work) {
        try {
            work();
        } catch (const StoreLockedError&) {
            return true;
        }
        return false;
    };
    for (int time = 0; time < 2; ++time) {
        CHECK_MSG(is_refused([&] { store->Read("locked"); }), "not the same as no such item");
        CHECK(is_refused([&] { device->Read(); }));
    }
    CHECK_MSG(is_refused([&] { store->Delete("locked"); }), "it is still there");
    CHECK(is_refused([&] { device->Delete(); }));
    CHECK(is_refused([&] { store->Write("locked", "{}"); }));
    CHECK(is_refused([&] { store->Write("another", "{}"); }));
    store->AskAgain();
    device->AskAgain();
    CHECK(is_refused([&] { store->Read("locked"); }));
    REQUIRE(keyring.Open());
    CHECK(store->Read("locked") == Bytes("{\"a\":1}"));
    CHECK(device->Read() == Bytes("keys"));
    CHECK(!store->Read("another"));
    store->Delete("locked");
    device->Delete();
    CHECK(!store->Read("locked") && !device->Read());
}
#endif

TEST(platform, TheMachineHasOneName) {
    const auto id = platform::MachineId();
    CHECK(id == platform::MachineId());
#ifdef _WIN32
    CHECK_EQ(id.size(), 32u);
#else
    CHECK(id.empty() || id.size() == 32);
#endif
}

} // namespace xsime::service::testing
