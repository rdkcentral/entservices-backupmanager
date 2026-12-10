/*
* If not stated otherwise in this file or this component's LICENSE file the
* following copyright and licenses apply:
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
*/

#include "BackupManagerImplementation.h"

#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <limits.h>
#include <stdlib.h>
#include <cstring>
#include <cerrno>
#include <vector>

#define DEFAULT_BACKUP_PATH "/opt/secure/persistent/settings_backup/"
#define DEFAULT_BACKUP_VARIANT "generic"

namespace WPEFramework {
namespace Plugin {

    // Validate backup path to prevent path traversal (RDKEMW-24515)
    bool isValidBackupPath(const std::string& path)
    {
        if (path.empty())
        {
            return false;
        }

        // The module's own default location is trusted; everything else is validated below
        if (path == DEFAULT_BACKUP_PATH)
        {
            return true;
        }

        // Reject embedded NUL bytes: C-string consumers would see a different path
        if (path.find('\0') != std::string::npos)
        {
            return false;
        }

        // Reject relative paths
        if (path[0] != '/')
        {
            return false;
        }

        // Reject path traversal sequences in lexical path
        if (path.find("..") != std::string::npos)
        {
            return false;
        }

        // Allow-listed safe prefixes for backup paths
        const std::vector<std::string> safePrefixes = {
            "/opt/",
            "/tmp/",
            "/var/tmp/"
        };

        // Check if the lexical path starts with a safe prefix
        bool isSafePrefix = false;
        for (const auto& prefix : safePrefixes)
        {
            if (path.compare(0, prefix.length(), prefix) == 0)
            {
                isSafePrefix = true;
                break;
            }
        }
        if (!isSafePrefix)
        {
            return false;
        }

        // Compare resolved paths against resolved roots so symlinked system roots (e.g. /tmp) still work
        std::vector<std::string> resolvedRoots;
        for (const auto& prefix : safePrefixes)
        {
            char rootBuf[PATH_MAX];
            resolvedRoots.push_back(realpath(prefix.c_str(), rootBuf) ? std::string(rootBuf) + "/" : prefix);
        }
        const auto withinRoots = [&resolvedRoots](const std::string& resolved) {
            const std::string candidate = resolved + "/";
            for (const auto& root : resolvedRoots)
            {
                if (candidate.compare(0, root.length(), root) == 0)
                {
                    return true;
                }
            }
            return false;
        };

        // Walk the components below the approved prefix with openat(O_NOFOLLOW|O_PATH): every
        // existing component must be a real directory (no symlink, FIFO, device or file), and
        // the deepest existing directory must resolve inside the roots. O_PATH never blocks.
        std::string prefixDir;
        for (const auto& prefix : safePrefixes)
        {
            if (path.compare(0, prefix.length(), prefix) == 0)
            {
                prefixDir = prefix.substr(0, prefix.length() - 1);
                break;
            }
        }
        int dirFd = open(prefixDir.c_str(), O_PATH | O_DIRECTORY | O_CLOEXEC);
        if (dirFd < 0)
        {
            return false;
        }
        size_t pos = prefixDir.length();
        while (pos < path.length())
        {
            const size_t next = path.find('/', pos + 1);
            const std::string component = path.substr(pos + 1, (next == std::string::npos ? path.length() : next) - pos - 1);
            pos = (next == std::string::npos) ? path.length() : next;
            if (component.empty())
            {
                continue;
            }
            const int fd = openat(dirFd, component.c_str(), O_PATH | O_NOFOLLOW | O_CLOEXEC);
            if (fd < 0)
            {
                if (errno != ENOENT)
                {
                    close(dirFd);
                    return false;
                }
                break;
            }
            struct stat info;
            const bool isDirectory = fstat(fd, &info) == 0 && S_ISDIR(info.st_mode);
            close(dirFd);
            dirFd = fd;
            if (!isDirectory)
            {
                close(dirFd);
                return false;
            }
        }

        char resolvedPath[PATH_MAX];
        const std::string descriptorPath = "/proc/self/fd/" + std::to_string(dirFd);
        const ssize_t resolvedLength = readlink(descriptorPath.c_str(), resolvedPath, sizeof(resolvedPath) - 1);
        close(dirFd);
        if (resolvedLength < 0)
        {
            return false;
        }
        resolvedPath[resolvedLength] = '\0';
        return withinRoots(std::string(resolvedPath));
    }

    SERVICE_REGISTRATION(BackupManagerImplementation, 1, 0);
    
    BackupManagerImplementation::BackupManagerImplementation()
    : _adminLock()
    , _service(nullptr)
    , _monitor(this)
    {
         LOGINFO("Create BackupManagerImplementation Instance");
    }

    BackupManagerImplementation::~BackupManagerImplementation()
    {
        LOGINFO("Call BackupManagerImplementation destructor\n");

        if (_service != nullptr) {
            _service->Unregister(&_monitor);
            _service->Release();
            _service = nullptr;
        }

        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);

        BackupProviderContainer::const_iterator it = _backupProviders.cbegin();
        while (it != _backupProviders.cend())
        {
            if ( it->second != nullptr)
            {
                it->second->Release();
            }
            ++it;
        }

         _backupProviders.clear();
        
    }

    uint32_t BackupManagerImplementation::Configure(PluginHost::IShell* service)
    {
        LOGINFO("Configuring BackupManagerImplementation");
        uint32_t status = Core::ERROR_NONE;
        ASSERT(service != nullptr);
        _service = service;
        _service->AddRef();

        _service->Register(&_monitor);

        return status;
    }

    void BackupManagerImplementation::MakeContext(const Exchange::BackupContext &contextIn, Exchange::BackupContext &contextOut) const
    {
        contextOut.scenario = contextIn.scenario;
        
        // Callers validate persistentPath before building the provider context
        contextOut.persistentPath = !contextIn.persistentPath.empty() ? contextIn.persistentPath : DEFAULT_BACKUP_PATH;
        
        contextOut.variant = !contextIn.variant.empty() ? contextIn.variant : DEFAULT_BACKUP_VARIANT;
    }

    Core::hresult BackupManagerImplementation::BackupSettings(const Exchange::BackupContext& context)
    {
        LOGINFO("BackupSettings scenario [%d] with persistentPath [%s] and variant [%s]", context.scenario, context.persistentPath.c_str(), context.variant.c_str());

        if (!context.persistentPath.empty() && !isValidBackupPath(context.persistentPath))
        {
            LOGERR("Invalid persistentPath");
            return Core::ERROR_INVALID_PARAMETER;
        }

        Exchange::BackupContext providerContext = context;
        MakeContext(context, providerContext);

        if (providerContext.persistentPath == DEFAULT_BACKUP_PATH 
            && access(providerContext.persistentPath.c_str(), W_OK) != 0 
            && mkdir(providerContext.persistentPath.c_str(), 0700) != 0)
        {
            LOGERR("Failed to create directory [%s] for backup data", providerContext.persistentPath.c_str());
            return Core::ERROR_GENERAL;
        }

        if (access(providerContext.persistentPath.c_str(), W_OK) != 0)
        {
            LOGERR("Backup path [%s] is not accessible for writing", providerContext.persistentPath.c_str());
            return Core::ERROR_INVALID_PARAMETER;
        }

        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);

        uint32_t status = Core::ERROR_NONE;
        BackupProviderContainer::const_iterator it = _backupProviders.cbegin();
        while (it != _backupProviders.cend())
        {
            if (it->second->Backup(providerContext) != Core::ERROR_NONE)
            {
                LOGERR("Backup failed for provider with callsign [%s]", it->first.c_str());
                status = Core::ERROR_GENERAL;
            }

            ++it;
        }
        return status;
    }

    Core::hresult BackupManagerImplementation::RestoreSettings(const Exchange::BackupContext& context)
    {
        LOGINFO("RestoreSettings scenario [%d] with persistentPath [%s] and variant [%s]", context.scenario, context.persistentPath.c_str(), context.variant.c_str());

        if (!context.persistentPath.empty() && !isValidBackupPath(context.persistentPath))
        {
            LOGERR("Invalid persistentPath");
            return Core::ERROR_INVALID_PARAMETER;
        }
 
        Exchange::BackupContext providerContext = context;
        MakeContext(context, providerContext);

        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);

        uint32_t status = Core::ERROR_NONE;
        BackupProviderContainer::const_iterator it = _backupProviders.cbegin();
        while (it != _backupProviders.cend())
        {            
            if (it->second->Restore(providerContext) != Core::ERROR_NONE)
            {
                LOGERR("Restore failed for provider with callsign [%s]", it->first.c_str());
                status = Core::ERROR_GENERAL;
            }   
            ++it;
        }

        return status;
    }

    Core::hresult BackupManagerImplementation::DeleteBackup(const Exchange::BackupContext& context)
    {
        LOGINFO("DeleteBackup scenario [%d] with persistentPath [%s] and variant [%s]", context.scenario, context.persistentPath.c_str(), context.variant.c_str());

        if (!context.persistentPath.empty() && !isValidBackupPath(context.persistentPath))
        {
            LOGERR("Invalid persistentPath");
            return Core::ERROR_INVALID_PARAMETER;
        }

        Exchange::BackupContext providerContext = context;
        MakeContext(context, providerContext);

        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);

        uint32_t status = Core::ERROR_NONE;
        BackupProviderContainer::const_iterator it = _backupProviders.cbegin();
        while (it != _backupProviders.cend())
        {            
            if (it->second->Delete(providerContext) != Core::ERROR_NONE)
            {
                LOGERR("Delete failed for provider with callsign [%s]", it->first.c_str());
                status = Core::ERROR_GENERAL;
                break;
            }
            ++it;
        }

        return status;
    }

    void BackupManagerImplementation::PluginActivated(const string& callsign, PluginHost::IShell* service)
    {
        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);
        BackupProviderContainer::iterator it = _backupProviders.find(callsign);
        if (it == _backupProviders.end())
        {
            // add to the list of backup providers
            Exchange::IBackupProvider *provider = service->QueryInterface<Exchange::IBackupProvider>();
            if (provider != nullptr)
            {
                _backupProviders[callsign] = provider;
                LOGINFO("Backup provider added for callsign: %s", callsign.c_str());
            }
        }
    }

    void BackupManagerImplementation::PluginDeactivated(const string& callsign, PluginHost::IShell* service)
    {
        Core::SafeSyncType<Core::CriticalSection> lock(_adminLock);
        BackupProviderContainer::iterator it = _backupProviders.find(callsign);
        if (it != _backupProviders.end())
        {
            // remove from the list of backup providers
            it->second->Release();
            _backupProviders.erase(it);
            LOGINFO("Backup provider removed for callsign: %s", callsign.c_str());
        }
    }


} // namespace Plugin
} // namespace WPEFramework
