/*
 * BLastro - Astronomical Image Processing Software
 * Copyright (C) 2026 Benjamin Land
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#pragma once
#include "core/GrayscaleImage.h"
#include "core/RGBImage.h"
#include "core/ImageBatch.h"
#include "core/MaskUtils.h"
#include <unordered_map>
#include <string>
#include <variant>
#include <vector>
#include <mutex>
#include <functional>
#include <optional>

namespace blastro {

using WorkspaceElement = std::variant<GrayscaleImagePtr, RGBImagePtr, ImageBatchPtr>;

class WorkspaceRegistry {
public:
    using ElementCallback = std::function<void(const std::string& name, bool visible)>;
    using UnregisterCallback = std::function<void(const std::string& name)>;
    using RenameCallback = std::function<void(const std::string& oldName, const std::string& newName)>;
    using MaskChangedCallback = std::function<void(const std::string& targetName)>;

    WorkspaceRegistry() = default;
    ~WorkspaceRegistry() = default;
    
    void setElementRegisteredCallback(ElementCallback cb) { std::lock_guard<std::mutex> lock(m_mutex); m_onRegister = cb; }
    void setElementUnregisteredCallback(UnregisterCallback cb) { std::lock_guard<std::mutex> lock(m_mutex); m_onUnregister = cb; }
    void setElementRenamedCallback(RenameCallback cb) { std::lock_guard<std::mutex> lock(m_mutex); m_onRename = cb; }
    void setMaskChangedCallback(MaskChangedCallback cb) { std::lock_guard<std::mutex> lock(m_mutex); m_onMaskChanged = cb; }

    bool registerElement(const std::string& name, WorkspaceElement element, bool visible = true);
    bool unregisterElement(const std::string& name);
    bool renameElement(const std::string& oldName, const std::string& newName);
    
    bool contains(const std::string& name) const;
    WorkspaceElement getElement(const std::string& name) const;
    
    std::vector<std::string> elementNames() const;

    // Mask management (associates a GrayscaleImage in this registry as a live mask for a target image)
    bool setMask(const std::string& targetName, const std::string& maskName,
                 bool inverted = false, bool visible = true, bool enabled = true);
    bool removeMask(const std::string& targetName);
    bool hasMask(const std::string& targetName) const;
    std::optional<MaskAttachment> getMaskAttachment(const std::string& targetName) const;
    GrayscaleImagePtr getMaskImage(const std::string& targetName) const;
    bool setMaskInverted(const std::string& targetName, bool inverted);
    bool setMaskVisible(const std::string& targetName, bool visible);
    bool setMaskEnabled(const std::string& targetName, bool enabled);
    std::unordered_map<std::string, MaskAttachment> allMasks() const;

private:
    static bool elementDimensions(const WorkspaceElement& elem, int& w, int& h);

    std::unordered_map<std::string, WorkspaceElement> m_registry;
    std::unordered_map<std::string, MaskAttachment> m_masks;
    mutable std::mutex m_mutex;

    ElementCallback m_onRegister;
    UnregisterCallback m_onUnregister;
    RenameCallback m_onRename;
    MaskChangedCallback m_onMaskChanged;
};

} // namespace blastro
