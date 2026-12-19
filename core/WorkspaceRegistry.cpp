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

#include "core/WorkspaceRegistry.h"
#include "core/Logger.h"
#include <algorithm>

namespace blastro {

bool WorkspaceRegistry::elementDimensions(const WorkspaceElement& elem, int& w, int& h) {
    if (std::holds_alternative<GrayscaleImagePtr>(elem)) {
        auto img = std::get<GrayscaleImagePtr>(elem);
        if (!img || !img->buffer()) return false;
        w = img->width();
        h = img->height();
        return w > 0 && h > 0;
    }
    if (std::holds_alternative<RGBImagePtr>(elem)) {
        auto img = std::get<RGBImagePtr>(elem);
        if (!img || !img->r() || !img->g() || !img->b()) return false;
        w = img->width();
        h = img->height();
        return w > 0 && h > 0;
    }
    return false;
}

bool WorkspaceRegistry::registerElement(const std::string& name, WorkspaceElement element, bool visible) {
    if (name.empty()) return false;
    ElementCallback cb;
    MaskChangedCallback maskCb;
    std::vector<std::string> affectedMaskTargets;
    std::vector<std::string> detachedReasons;
    std::string typeStr = "Unknown Element";
    std::string details;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_registry[name] = element;
        cb = m_onRegister;
        maskCb = m_onMaskChanged;

        if (std::holds_alternative<GrayscaleImagePtr>(element)) {
            auto img = std::get<GrayscaleImagePtr>(element);
            typeStr = "Grayscale Image";
            details = img ? (std::to_string(img->width()) + "x" + std::to_string(img->height())) : "null";
        } else if (std::holds_alternative<RGBImagePtr>(element)) {
            auto img = std::get<RGBImagePtr>(element);
            typeStr = "RGB Image";
            details = img ? (std::to_string(img->width()) + "x" + std::to_string(img->height())) : "null";
        } else if (std::holds_alternative<ImageBatchPtr>(element)) {
            auto batch = std::get<ImageBatchPtr>(element);
            typeStr = "Image Batch";
            details = batch ? (std::to_string(batch->count()) + " frames") : "null";
        }

        // Validate existing mask attached to `name`
        auto selfMaskIt = m_masks.find(name);
        if (selfMaskIt != m_masks.end()) {
            int tw = 0, th = 0, mw = 0, mh = 0;
            bool valid = elementDimensions(element, tw, th);
            auto mRegIt = m_registry.find(selfMaskIt->second.maskName);
            if (valid && mRegIt != m_registry.end() &&
                std::holds_alternative<GrayscaleImagePtr>(mRegIt->second) &&
                elementDimensions(mRegIt->second, mw, mh) &&
                tw == mw && th == mh) {
                // Still valid
            } else {
                detachedReasons.push_back("Detached mask '" + selfMaskIt->second.maskName +
                                          "' from '" + name + "' due to incompatible type/dimensions.");
                m_masks.erase(selfMaskIt);
                affectedMaskTargets.push_back(name);
            }
        }

        // Check targets that use `name` as their mask
        bool isGray = std::holds_alternative<GrayscaleImagePtr>(element);
        int mw = 0, mh = 0;
        bool validGray = isGray && elementDimensions(element, mw, mh);
        for (auto it = m_masks.begin(); it != m_masks.end(); ) {
            if (it->second.maskName == name) {
                const std::string targetName = it->first;
                int tw = 0, th = 0;
                auto tRegIt = m_registry.find(targetName);
                if (!validGray || tRegIt == m_registry.end() ||
                    !elementDimensions(tRegIt->second, tw, th) ||
                    tw != mw || th != mh) {
                    detachedReasons.push_back("Detached mask '" + name + "' from '" + targetName +
                                              "' because mask dimensions/type changed.");
                    it = m_masks.erase(it);
                } else {
                    ++it;
                }
                affectedMaskTargets.push_back(targetName);
            } else {
                ++it;
            }
        }
    }

    Logger::info("Workspace", QString("Registered %1: '%2' (%3)%4")
                 .arg(QString::fromStdString(typeStr))
                 .arg(QString::fromStdString(name))
                 .arg(QString::fromStdString(details))
                 .arg(visible ? "" : " [hidden]"));

    for (const auto& reason : detachedReasons) {
        Logger::info("Mask", QString::fromStdString(reason));
    }

    if (cb) {
        cb(name, visible);
    }
    if (maskCb) {
        for (const auto& target : affectedMaskTargets) {
            maskCb(target);
        }
    }
    return true;
}

bool WorkspaceRegistry::unregisterElement(const std::string& name) {
    UnregisterCallback cb;
    MaskChangedCallback maskCb;
    std::vector<std::string> affectedMaskTargets;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_registry.find(name);
        if (it == m_registry.end()) return false;
        m_registry.erase(it);
        cb = m_onUnregister;
        maskCb = m_onMaskChanged;

        // Remove mask attached to `name`
        m_masks.erase(name);

        // Detach `name` from any targets using it as a mask
        for (auto mit = m_masks.begin(); mit != m_masks.end(); ) {
            if (mit->second.maskName == name) {
                affectedMaskTargets.push_back(mit->first);
                mit = m_masks.erase(mit);
            } else {
                ++mit;
            }
        }
    }

    Logger::info("Workspace", QString("Unregistered '%1'").arg(QString::fromStdString(name)));

    if (cb) {
        cb(name);
    }
    if (maskCb) {
        for (const auto& target : affectedMaskTargets) {
            maskCb(target);
        }
    }
    return true;
}

bool WorkspaceRegistry::renameElement(const std::string& oldName, const std::string& newName) {
    if (newName.empty() || oldName == newName) return false;
    RenameCallback cb;
    MaskChangedCallback maskCb;
    std::vector<std::string> affectedMaskTargets;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_registry.find(oldName);
        if (it == m_registry.end()) return false;
        if (m_registry.find(newName) != m_registry.end()) return false; // Target name exists
        
        auto element = it->second;
        m_registry.erase(it);
        m_registry[newName] = element;
        cb = m_onRename;
        maskCb = m_onMaskChanged;

        // Update target key if `oldName` had a mask
        auto selfMaskIt = m_masks.find(oldName);
        if (selfMaskIt != m_masks.end()) {
            MaskAttachment att = selfMaskIt->second;
            m_masks.erase(selfMaskIt);
            m_masks[newName] = att;
            affectedMaskTargets.push_back(newName);
        }

        // Update any targets referencing `oldName` as their mask
        for (auto& kv : m_masks) {
            if (kv.second.maskName == oldName) {
                kv.second.maskName = newName;
                affectedMaskTargets.push_back(kv.first);
            }
        }
    }

    Logger::info("Workspace", QString("Renamed '%1' to '%2'")
                 .arg(QString::fromStdString(oldName))
                 .arg(QString::fromStdString(newName)));

    if (cb) {
        cb(oldName, newName);
    }
    if (maskCb) {
        for (const auto& target : affectedMaskTargets) {
            maskCb(target);
        }
    }
    return true;
}

bool WorkspaceRegistry::contains(const std::string& name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_registry.find(name) != m_registry.end();
}

WorkspaceElement WorkspaceRegistry::getElement(const std::string& name) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_registry.find(name);
    if (it != m_registry.end()) {
        return it->second;
    }
    return WorkspaceElement(); // Returns valueless or empty variant
}

std::vector<std::string> WorkspaceRegistry::elementNames() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    std::vector<std::string> names;
    names.reserve(m_registry.size());
    for (const auto& pair : m_registry) {
        names.push_back(pair.first);
    }
    // Sort names for predictable display order
    std::sort(names.begin(), names.end());
    return names;
}

bool WorkspaceRegistry::setMask(const std::string& targetName, const std::string& maskName,
                                bool inverted, bool visible, bool enabled) {
    if (targetName.empty() || maskName.empty() || targetName == maskName) return false;
    MaskChangedCallback maskCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto tIt = m_registry.find(targetName);
        auto mIt = m_registry.find(maskName);
        if (tIt == m_registry.end() || mIt == m_registry.end()) return false;
        if (!std::holds_alternative<GrayscaleImagePtr>(mIt->second)) return false;

        int tw = 0, th = 0, mw = 0, mh = 0;
        if (!elementDimensions(tIt->second, tw, th) || !elementDimensions(mIt->second, mw, mh)) {
            return false;
        }
        if (tw != mw || th != mh) return false;

        MaskAttachment att;
        att.maskName = maskName;
        att.enabled = enabled;
        att.inverted = inverted;
        att.visible = visible;
        m_masks[targetName] = att;
        maskCb = m_onMaskChanged;
    }

    Logger::info("Mask", QString("Set mask '%1' on '%2'%3")
                 .arg(QString::fromStdString(maskName))
                 .arg(QString::fromStdString(targetName))
                 .arg(inverted ? " [inverted]" : ""));

    if (maskCb) {
        maskCb(targetName);
    }
    return true;
}

bool WorkspaceRegistry::removeMask(const std::string& targetName) {
    MaskChangedCallback maskCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_masks.find(targetName);
        if (it == m_masks.end()) return false;
        m_masks.erase(it);
        maskCb = m_onMaskChanged;
    }

    Logger::info("Mask", QString("Removed mask from '%1'").arg(QString::fromStdString(targetName)));

    if (maskCb) {
        maskCb(targetName);
    }
    return true;
}

bool WorkspaceRegistry::hasMask(const std::string& targetName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_masks.find(targetName) != m_masks.end();
}

std::optional<MaskAttachment> WorkspaceRegistry::getMaskAttachment(const std::string& targetName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_masks.find(targetName);
    if (it != m_masks.end()) {
        return it->second;
    }
    return std::nullopt;
}

GrayscaleImagePtr WorkspaceRegistry::getMaskImage(const std::string& targetName) const {
    std::lock_guard<std::mutex> lock(m_mutex);
    auto it = m_masks.find(targetName);
    if (it == m_masks.end()) return nullptr;

    auto tIt = m_registry.find(targetName);
    auto mIt = m_registry.find(it->second.maskName);
    if (tIt == m_registry.end() || mIt == m_registry.end()) return nullptr;
    if (!std::holds_alternative<GrayscaleImagePtr>(mIt->second)) return nullptr;

    int tw = 0, th = 0, mw = 0, mh = 0;
    if (!elementDimensions(tIt->second, tw, th) || !elementDimensions(mIt->second, mw, mh)) {
        return nullptr;
    }
    if (tw != mw || th != mh) return nullptr;

    return std::get<GrayscaleImagePtr>(mIt->second);
}

bool WorkspaceRegistry::setMaskInverted(const std::string& targetName, bool inverted) {
    MaskChangedCallback maskCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_masks.find(targetName);
        if (it == m_masks.end()) return false;
        if (it->second.inverted == inverted) return true;
        it->second.inverted = inverted;
        maskCb = m_onMaskChanged;
    }

    if (maskCb) {
        maskCb(targetName);
    }
    return true;
}

bool WorkspaceRegistry::setMaskVisible(const std::string& targetName, bool visible) {
    MaskChangedCallback maskCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_masks.find(targetName);
        if (it == m_masks.end()) return false;
        if (it->second.visible == visible) return true;
        it->second.visible = visible;
        maskCb = m_onMaskChanged;
    }

    if (maskCb) {
        maskCb(targetName);
    }
    return true;
}

bool WorkspaceRegistry::setMaskEnabled(const std::string& targetName, bool enabled) {
    MaskChangedCallback maskCb;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        auto it = m_masks.find(targetName);
        if (it == m_masks.end()) return false;
        if (it->second.enabled == enabled) return true;
        it->second.enabled = enabled;
        maskCb = m_onMaskChanged;
    }

    if (maskCb) {
        maskCb(targetName);
    }
    return true;
}

std::unordered_map<std::string, MaskAttachment> WorkspaceRegistry::allMasks() const {
    std::lock_guard<std::mutex> lock(m_mutex);
    return m_masks;
}

} // namespace blastro
