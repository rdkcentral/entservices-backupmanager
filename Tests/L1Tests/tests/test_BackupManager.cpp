/**
* If not stated otherwise in this file or this component's LICENSE
* file the following copyright and licenses apply:
*
* Copyright 2026 RDK Management
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
**/


#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include <atomic>
#include <limits>
#include <vector>
#include <sys/stat.h>
#include <unistd.h>

#include "COMLinkMock.h"
#include "BackupManager.h"
#include "BackupManagerImplementation.h"
#include "ServiceMock.h"
#include "ThunderPortability.h"
#include "WrapsMock.h"

using ::testing::_;
using ::testing::Invoke;
using ::testing::NiceMock;
using namespace WPEFramework;

class BackupProviderMock : public Exchange::IBackupProvider {
public:
    BackupProviderMock() = default;
    virtual ~BackupProviderMock() override = default;

    MOCK_METHOD(uint32_t, Backup, (const Exchange::BackupContext& context), (override));
    MOCK_METHOD(uint32_t, Restore, (const Exchange::BackupContext& context), (override));
    MOCK_METHOD(uint32_t, Delete, (const Exchange::BackupContext& context), (override));

    MOCK_METHOD(uint32_t, AddRef, (), (const, override));
    MOCK_METHOD(uint32_t, Release, (), (const, override));
    MOCK_METHOD(void*, QueryInterface, (const uint32_t interfaceId), (override));
};

class BackupManagerTest : public ::testing::Test {
protected:
    Core::ProxyType<Plugin::BackupManager> plugin;
    Core::JSONRPC::Handler& handler;
    Core::JSONRPC::Context connection;
    Core::JSONRPC::Message message;
    NiceMock<ServiceMock> service;
    NiceMock<COMLinkMock> comLinkMock;
    NiceMock<BackupProviderMock> backupProviderMock;

    string response;
    WrapsImplMock* p_wrapsImplMock = nullptr;
    ServiceMock* p_serviceMock = nullptr;

    BackupManagerTest()
        : plugin(Core::ProxyType<Plugin::BackupManager>::Create())
        , handler(*plugin)
        , connection(1, 0, "")
    {
        p_serviceMock = new NiceMock<ServiceMock>;

        p_wrapsImplMock = new NiceMock<WrapsImplMock>;
        Wraps::setImpl(p_wrapsImplMock);

        ON_CALL(backupProviderMock, QueryInterface(_))
            .WillByDefault(Return(&backupProviderMock));

        plugin->Initialize(&service);
    }

    ~BackupManagerTest() override
    {
        plugin->Deinitialize(&service);

        if (p_serviceMock != nullptr) {
            delete p_serviceMock;
            p_serviceMock = nullptr;
        }

        Wraps::setImpl(nullptr);
        if (p_wrapsImplMock != nullptr) {
            delete p_wrapsImplMock;
            p_wrapsImplMock = nullptr;
        }
    }
};

class BackupManagerTestProvider : public BackupManagerTest {
public:
    BackupManagerTestProvider() : BackupManagerTest() {
        ON_CALL(service, QueryInterface(Exchange::IBackupProvider::ID))
            .WillByDefault(::testing::Return(static_cast<void*>(&backupProviderMock)));

        Exchange::IBackupManager* backupManagerInterface = static_cast<Exchange::IBackupManager*>(plugin->QueryInterface(Exchange::IBackupManager::ID));

        if (backupManagerInterface != nullptr) {
            static_cast<Plugin::BackupManagerImplementation*>(backupManagerInterface)->PluginActivated("TestBackupProvider", &service);
        }
    }

    ~BackupManagerTestProvider() override {
        Exchange::IBackupManager* backupManagerInterface = static_cast<Exchange::IBackupManager*>(plugin->QueryInterface(Exchange::IBackupManager::ID));

        if (backupManagerInterface != nullptr) {
            static_cast<Plugin::BackupManagerImplementation*>(backupManagerInterface)->PluginDeactivated("TestBackupProvider", &service);
        }
    }
};

TEST_F(BackupManagerTestProvider, BackupSettingsSuccess)
{
    EXPECT_CALL(backupProviderMock, Backup(_))
        .WillOnce(testing::Return(Core::ERROR_NONE));

    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTestProvider, BackupSettingsFailure)
{
    EXPECT_CALL(backupProviderMock, Backup(_))
        .WillOnce(testing::Return(Core::ERROR_GENERAL));

    EXPECT_EQ(Core::ERROR_GENERAL, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTest, BackupSettingsNoProviders)
{
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTest, BackupSettingsInvalidParams)
{
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/invalid_path\"}}"), response));
}

TEST_F(BackupManagerTestProvider, RestoreSettingsSuccess)
{
    EXPECT_CALL(backupProviderMock, Restore(_))
        .WillOnce(testing::Return(Core::ERROR_NONE));

    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTestProvider, RestoreSettingsFailure)
{
    EXPECT_CALL(backupProviderMock, Restore(_))
        .WillOnce(testing::Return(Core::ERROR_GENERAL));

    EXPECT_EQ(Core::ERROR_GENERAL, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTest, RestoreSettingsNoProviders)
{
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTestProvider, DeleteBackupSuccess)
{
    EXPECT_CALL(backupProviderMock, Delete(_))
        .WillOnce(testing::Return(Core::ERROR_NONE));

    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTestProvider, DeleteBackupFailure)
{
    EXPECT_CALL(backupProviderMock, Delete(_))
        .WillOnce(testing::Return(Core::ERROR_GENERAL));

    EXPECT_EQ(Core::ERROR_GENERAL, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

TEST_F(BackupManagerTest, DeleteBackupNoProviders)
{
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\"}}"), response));
}

// RDKEMW-24515: Path traversal regression tests
TEST_F(BackupManagerTest, PathTraversalRejected)
{
    // Test path traversal sequences
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/opt/../../../etc/passwd\"}}"), response));
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/tmp/../etc/shadow\"}}"), response));
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/var/tmp/../../root/.ssh\"}}"), response));
}

TEST_F(BackupManagerTest, RelativePathRejected)
{
    // Test relative paths are rejected
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"relative/path\"}}"), response));
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"../etc/passwd\"}}"), response));
}

TEST_F(BackupManagerTest, InvalidPrefixRejected)
{
    // Test paths outside allowed prefixes
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/etc/passwd\"}}"), response));
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/root/.ssh\"}}"), response));
    EXPECT_EQ(Core::ERROR_INVALID_PARAMETER, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/home/user/.config\"}}"), response));
}

TEST_F(BackupManagerTest, ValidPathAccepted)
{
    // Test valid paths within allowed prefixes
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/opt/secure/persistent/settings_backup/\"}}"), response));
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("restoreSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/tmp/backup/\"}}"), response));
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("deleteBackup"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"/var/tmp/backup/\"}}"), response));
}

TEST_F(BackupManagerTest, EmptyPathDefaults)
{
    // Test empty path defaults to safe default
    EXPECT_EQ(Core::ERROR_NONE, handler.Invoke(connection, _T("backupSettings"), _T("{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"\"}}"), response));
}

// RDKEMW-24515: Filesystem-backed regression tests; rejected paths must never reach a provider
class BackupManagerPathTest : public BackupManagerTestProvider {
protected:
    std::string root;

    BackupManagerPathTest() : BackupManagerTestProvider()
    {
        char dir[] = "/tmp/backupmgr-path-XXXXXX";
        const char* created = mkdtemp(dir);
        root = created ? created : "";
    }

    ~BackupManagerPathTest() override
    {
        if (root.empty())
        {
            return;
        }
        unlink((root + "/fifo").c_str());
        unlink((root + "/link").c_str());
        unlink((root + "/dirlink").c_str());
        unlink((root + "/dangle").c_str());
        rmdir((root + "/real").c_str());
        rmdir(root.c_str());
    }

    string Request(const char* method, const std::string& path, uint32_t expected)
    {
        string out;
        const std::string params = "{\"context\":{\"scenario\":\"HOSPITALITY_RESET\", \"persistentPath\":\"" + path + "\"}}";
        EXPECT_EQ(expected, handler.Invoke(connection, method, params, out));
        return out;
    }
};

TEST_F(BackupManagerPathTest, UnsafePathsNeverReachProvider)
{
    ASSERT_FALSE(root.empty());
    ASSERT_EQ(0, mkfifo((root + "/fifo").c_str(), 0600));
    ASSERT_EQ(0, symlink("/etc", (root + "/link").c_str()));
    ASSERT_EQ(0, mkdir((root + "/real").c_str(), 0700));
    ASSERT_EQ(0, symlink((root + "/real").c_str(), (root + "/dirlink").c_str()));
    ASSERT_EQ(0, symlink("/nonexistent-backup-target", (root + "/dangle").c_str()));

    EXPECT_CALL(backupProviderMock, Backup(_)).Times(0);
    EXPECT_CALL(backupProviderMock, Restore(_)).Times(0);
    EXPECT_CALL(backupProviderMock, Delete(_)).Times(0);

    for (const std::string& path : std::vector<std::string>{
             root + "/fifo",
             root + "/fifo/sub",
             root + "/link",
             root + "/link/newdir/",
             root + "/dirlink",
             root + "/dirlink/sub/",
             root + "/dangle/sub/",
             "/opt/../etc",
             "/etc/backup/"}) {
        Request("backupSettings", path, Core::ERROR_INVALID_PARAMETER);
        Request("restoreSettings", path, Core::ERROR_INVALID_PARAMETER);
        Request("deleteBackup", path, Core::ERROR_INVALID_PARAMETER);
    }
}

TEST_F(BackupManagerPathTest, ExistingAndNewDirectoriesReachProvider)
{
    ASSERT_FALSE(root.empty());
    ASSERT_EQ(0, mkdir((root + "/real").c_str(), 0700));

    EXPECT_CALL(backupProviderMock, Backup(_)).Times(1).WillOnce(testing::Return(Core::ERROR_NONE));
    EXPECT_CALL(backupProviderMock, Restore(_)).Times(1).WillOnce(testing::Return(Core::ERROR_NONE));
    EXPECT_CALL(backupProviderMock, Delete(_)).Times(1).WillOnce(testing::Return(Core::ERROR_NONE));

    Request("backupSettings", root + "/real/", Core::ERROR_NONE);
    Request("restoreSettings", root + "/real/", Core::ERROR_NONE);
    Request("deleteBackup", root + "/real/not-yet-created/", Core::ERROR_NONE);
}
