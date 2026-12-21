/**
 * @file file_source.h
 * @brief Lectura por posición de archivos grandes (vídeos), para servirlos por HTTP con rangos.
 *
 * - PC: se abre por ruta (UTF-8, también en Windows).
 * - Android: se recibe un descriptor de archivo (ContentResolver) y se lee con pread().
 */
#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

namespace vtv {

class FileSource {
public:
    virtual ~FileSource() = default;
    virtual uint64_t size() const = 0;
    /// Lee hasta @p len bytes desde @p offset. Devuelve los leídos (0 al final) o -1 si falla.
    virtual long long readAt(uint64_t offset, void* buf, size_t len) = 0;
};

/// Abre un archivo por ruta. nullptr si no existe o no se puede leer.
std::shared_ptr<FileSource> openFileSource(const std::filesystem::path& path);

#ifndef _WIN32
/// Usa un descriptor ya abierto (se cierra al destruir el objeto). Solo POSIX/Android.
std::shared_ptr<FileSource> fileSourceFromFd(int fd);
#endif

/// Tipo MIME según la extensión ("video/x-matroska" para .mkv, etc.). Vacío si no se conoce.
std::string mimeFromExtension(const std::string& fileName);

} // namespace vtv
