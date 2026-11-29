#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// Lecture et écriture de JSON, juste assez pour l'API du classement : un
// arbre de valeurs, des accès qui ne lèvent jamais d'erreur (une valeur
// absente ou d'un autre type rend la valeur par défaut).
namespace core {

class Json {
  public:
    enum class Type : uint8_t { Null, Bool, Number, String, Array, Object };

    Json() = default;
    static Json parse(const std::string& text, bool* ok = nullptr);

    Type type() const { return type_; }
    bool isNull() const { return type_ == Type::Null; }

    // Membre d'un objet, élément d'un tableau ; une valeur nulle sinon.
    const Json& operator[](const char* key) const;
    const Json& operator[](size_t index) const;
    const Json& operator[](int index) const { return index < 0 ? (*this)[static_cast<size_t>(-1)] : (*this)[static_cast<size_t>(index)]; }
    size_t size() const;
    bool has(const char* key) const;

    bool asBool(bool fallback = false) const { return type_ == Type::Bool ? bool_ : fallback; }
    double asNumber(double fallback = 0.0) const { return type_ == Type::Number ? number_ : fallback; }
    int asInt(int fallback = 0) const { return type_ == Type::Number ? static_cast<int>(number_) : fallback; }
    int64_t asInt64(int64_t fallback = 0) const { return type_ == Type::Number ? static_cast<int64_t>(number_) : fallback; }
    const std::string& asString() const;

    // Écriture d'une chaîne en JSON, guillemets compris.
    static std::string quote(const std::string& s);

  private:
    Type type_ = Type::Null;
    bool bool_ = false;
    double number_ = 0.0;
    std::string string_;
    std::vector<Json> array_;
    std::map<std::string, Json> object_;

    friend struct JsonParser;
};

} // namespace core
