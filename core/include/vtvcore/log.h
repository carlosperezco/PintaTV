/**
 * @file log.h
 * @brief Registro de mensajes sencillo y seguro entre hilos.
 */
#pragma once

#include <functional>
#include <string>

namespace vtv::log {

/// Nivel de un mensaje.
enum class Level { Debug = 0, Info = 1, Warn = 2, Error = 3 };

/// Fija el nivel mínimo que se registra (por defecto Info).
void setLevel(Level level);

/// Nivel mínimo actual.
Level level();

/// true si los mensajes de ese nivel se registran (evita construir textos inútiles).
bool enabled(Level level);

/**
 * @brief Función opcional que recibe cada mensaje además de stderr.
 * Se llama con un cerrojo tomado: no debe volver a escribir en el registro.
 */
using Sink = std::function<void(Level, const std::string& tag, const std::string& msg)>;
void setSink(Sink sink);

/// Escribe un mensaje si su nivel es suficiente.
void write(Level level, const char* tag, const std::string& msg);

inline void debug(const char* tag, const std::string& msg) { if (enabled(Level::Debug)) write(Level::Debug, tag, msg); }
inline void info(const char* tag, const std::string& msg)  { write(Level::Info, tag, msg); }
inline void warn(const char* tag, const std::string& msg)  { write(Level::Warn, tag, msg); }
inline void error(const char* tag, const std::string& msg) { write(Level::Error, tag, msg); }

} // namespace vtv::log
