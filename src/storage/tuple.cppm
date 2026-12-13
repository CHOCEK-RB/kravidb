/// \file
/// \brief Binary serialization of tuples (`Tuple`).

export module storage.tuple;

import std;

namespace kravidb::storage::detail {

/// \brief Writes a scalar value raw at the end of a buffer.
/// \tparam T Scalar type to write.
/// \param out Destination buffer.
/// \param value Value to serialize (its bytes are copied as-is).
template <typename T>
void write_raw(std::vector<std::byte>& out, T value) {
  const auto raw = std::bit_cast<std::array<std::byte, sizeof(T)>>(value);
  out.insert(out.end(), raw.begin(), raw.end());
}

/// \brief Reads a scalar value raw from a buffer.
/// \tparam T Scalar type to read.
/// \param buffer Source bytes.
/// \param offset Read offset; advances by `sizeof(T)`.
/// \return The value read, or `std::nullopt` if there are not enough bytes left.
template <typename T>
[[nodiscard]] auto read_raw(std::span<const std::byte> buffer, std::size_t& offset)
    -> std::optional<T> {
  if (buffer.size() < offset || buffer.size() - offset < sizeof(T)) {
    return std::nullopt;
  }
  std::array<std::byte, sizeof(T)> raw{};
  std::ranges::copy(buffer.subspan(offset, sizeof(T)), raw.begin());
  offset += sizeof(T);
  return std::bit_cast<T>(raw);
}

}  // namespace kravidb::storage::detail

export namespace kravidb::storage {

/// \brief Type of a field inside a serialized tuple.
enum class FieldType : std::uint8_t {
  /// \brief Signed 64-bit integer.
  Int = 0,

  /// \brief Variable-length string (`u32` length prefix plus bytes).
  Varchar = 1,

  /// \brief Fixed-point decimal (`u8` scale plus `i64` unscaled value).
  Decimal = 2,

  /// \brief 64-bit IEEE-754 floating point.
  Float = 3,

  /// \brief Boolean stored as one byte (`0` or `1`).
  Boolean = 4,
};

/// \brief Exact fixed-point value: `unscaled / 10^scale`.
struct Decimal {
  /// \brief Number of decimal digits after the point.
  std::uint8_t scale{0};

  /// \brief Value without the decimal point.
  std::int64_t unscaled{0};

  /// \brief Compares two decimal values field by field.
  [[nodiscard]] auto operator==(const Decimal&) const -> bool = default;
};

/// \brief Largest supported decimal scale (`DECIMAL(p,s)` with `p <= 18`).
inline constexpr std::uint8_t decimal_max_scale{18};

/// \brief High bit set on the serialized field-count word when MVCC `(xmin, xmax)` follows.
inline constexpr std::uint32_t tuple_mvcc_flag{0x8000'0000U};

/// \brief Value of a field: integer, string, decimal, float, or boolean.
using Field = std::variant<std::int64_t, std::string, Decimal, double, bool>;

/// \brief Ordered collection of fields with its own binary serialization and MVCC metadata.
///
/// The legacy serialized format is `[u32 field_count]` followed by each field.
/// When serialized with MVCC metadata, the top bit (`tuple_mvcc_flag`) is set on
/// the first `u32` and `[u32 xmin][u32 xmax]` immediately follow before the fields.
class Tuple {
  public:
  /// \brief Builds an empty tuple.
  Tuple() = default;

  /// \brief Builds a tuple from its fields (defaults to committed bootstrap `xmin = 1, xmax = 0`).
  /// \param fields Fields in order.
  // NOLINTNEXTLINE(bugprone-easily-swappable-parameters)
  explicit Tuple(std::vector<Field> fields, std::uint32_t xmin = 1, std::uint32_t xmax = 0)
      : fields_{std::move(fields)}, xmin_{xmin}, xmax_{xmax} {}

  /// \brief Transaction id that created this tuple.
  [[nodiscard]] auto xmin() const noexcept -> std::uint32_t { return xmin_; }

  /// \brief Transaction id that deleted this tuple (0 if live).
  [[nodiscard]] auto xmax() const noexcept -> std::uint32_t { return xmax_; }

  /// \brief Updates the creator transaction id.
  auto set_xmin(std::uint32_t value) noexcept -> void { xmin_ = value; }

  /// \brief Updates the deleter transaction id.
  auto set_xmax(std::uint32_t value) noexcept -> void { xmax_ = value; }

  /// \brief Number of fields in the tuple.
  [[nodiscard]] auto field_count() const noexcept -> std::size_t { return fields_.size(); }

  /// \brief Read-only access to the fields, in order.
  [[nodiscard]] auto fields() const noexcept -> const std::vector<Field>& { return fields_; }

  /// \brief Size in bytes of the legacy serialized representation.
  [[nodiscard]] auto serialized_size() const noexcept -> std::size_t {
    std::size_t total = sizeof(std::uint32_t);
    for (const auto& field : fields_) {
      total += sizeof(std::uint8_t);
      if (const auto* text = std::get_if<std::string>(&field)) {
        total += sizeof(std::uint32_t) + text->size();
      } else if (std::holds_alternative<Decimal>(field)) {
        total += sizeof(std::uint8_t) + sizeof(std::int64_t);
      } else if (std::holds_alternative<double>(field)) {
        total += sizeof(double);
      } else if (std::holds_alternative<bool>(field)) {
        total += sizeof(std::uint8_t);
      } else {
        total += sizeof(std::int64_t);
      }
    }
    return total;
  }

  /// \brief Serializes the tuple (legacy format without MVCC header).
  [[nodiscard]] auto serialize() const -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(serialized_size());
    detail::write_raw(out, static_cast<std::uint32_t>(fields_.size()));
    append_fields(out);
    return out;
  }

  /// \brief Serializes the tuple with the 8-byte MVCC `(xmin, xmax)` header.
  [[nodiscard]] auto serialize_with_mvcc() const -> std::vector<std::byte> {
    std::vector<std::byte> out;
    out.reserve(serialized_size() + (2 * sizeof(std::uint32_t)));
    detail::write_raw(out, static_cast<std::uint32_t>(fields_.size()) | tuple_mvcc_flag);
    detail::write_raw(out, xmin_);
    detail::write_raw(out, xmax_);
    append_fields(out);
    return out;
  }

  /// \brief Patches `xmax` in-place inside a serialized MVCC tuple buffer.
  /// \return `true` if the buffer had an MVCC header and was patched, `false` otherwise.
  [[nodiscard]] static auto patch_xmax(std::span<std::byte> buffer, std::uint32_t xmax) -> bool {
    constexpr std::size_t mvcc_prefix_bytes = 3 * sizeof(std::uint32_t);
    if (buffer.size() < mvcc_prefix_bytes) {
      return false;
    }
    std::uint32_t header_word{0};
    std::memcpy(&header_word, buffer.data(), sizeof(header_word));
    if ((header_word & tuple_mvcc_flag) == 0U) {
      return false;
    }
    constexpr std::size_t xmax_offset = 2 * sizeof(std::uint32_t);
    std::memcpy(buffer.subspan(xmax_offset, sizeof(xmax)).data(), &xmax, sizeof(xmax));
    return true;
  }

  /// \brief Rebuilds a tuple from either legacy or MVCC binary representation.
  [[nodiscard]] static auto deserialize(std::span<const std::byte> buffer) -> std::optional<Tuple> {
    std::size_t offset = 0;
    const auto raw_count = detail::read_raw<std::uint32_t>(buffer, offset);
    if (!raw_count) {
      return std::nullopt;
    }
    std::uint32_t count = *raw_count;
    std::uint32_t xmin = 1;
    std::uint32_t xmax = 0;
    if ((count & tuple_mvcc_flag) != 0U) {
      count &= ~tuple_mvcc_flag;
      const auto parsed_xmin = detail::read_raw<std::uint32_t>(buffer, offset);
      const auto parsed_xmax = detail::read_raw<std::uint32_t>(buffer, offset);
      if (!parsed_xmin || !parsed_xmax) {
        return std::nullopt;
      }
      xmin = *parsed_xmin;
      xmax = *parsed_xmax;
    }
    std::vector<Field> fields;
    for (std::uint32_t index = 0; index < count; ++index) {
      const auto type = detail::read_raw<std::uint8_t>(buffer, offset);
      if (!type) {
        return std::nullopt;
      }
      if (*type == static_cast<std::uint8_t>(FieldType::Int)) {
        const auto value = detail::read_raw<std::int64_t>(buffer, offset);
        if (!value) {
          return std::nullopt;
        }
        fields.emplace_back(*value);
      } else if (*type == static_cast<std::uint8_t>(FieldType::Varchar)) {
        const auto length = detail::read_raw<std::uint32_t>(buffer, offset);
        if (!length || buffer.size() - offset < *length) {
          return std::nullopt;
        }
        const std::size_t text_length = *length;
        std::string text;
        text.reserve(text_length);
        for (const std::byte raw : buffer.subspan(offset, text_length)) {
          text.push_back(static_cast<char>(raw));
        }
        fields.emplace_back(std::move(text));
        offset += text_length;
      } else if (*type == static_cast<std::uint8_t>(FieldType::Decimal)) {
        const auto scale = detail::read_raw<std::uint8_t>(buffer, offset);
        const auto unscaled = detail::read_raw<std::int64_t>(buffer, offset);
        if (!scale || !unscaled || *scale > decimal_max_scale) {
          return std::nullopt;
        }
        fields.emplace_back(Decimal{.scale = *scale, .unscaled = *unscaled});
      } else if (*type == static_cast<std::uint8_t>(FieldType::Float)) {
        const auto value = detail::read_raw<double>(buffer, offset);
        if (!value) {
          return std::nullopt;
        }
        fields.emplace_back(*value);
      } else if (*type == static_cast<std::uint8_t>(FieldType::Boolean)) {
        const auto value = detail::read_raw<std::uint8_t>(buffer, offset);
        if (!value || *value > 1) {
          return std::nullopt;
        }
        fields.emplace_back(*value != 0);
      } else {
        return std::nullopt;
      }
    }
    return Tuple{std::move(fields), xmin, xmax};
  }

  /// \brief Compares two tuples field by field.
  [[nodiscard]] auto operator==(const Tuple& other) const -> bool {
    return fields_ == other.fields_;
  }

  private:
  auto append_fields(std::vector<std::byte>& out) const -> void {
    for (const auto& field : fields_) {
      if (const auto* text = std::get_if<std::string>(&field)) {
        detail::write_raw(out, static_cast<std::uint8_t>(FieldType::Varchar));
        detail::write_raw(out, static_cast<std::uint32_t>(text->size()));
        for (const char character : *text) {
          out.push_back(static_cast<std::byte>(character));
        }
      } else if (const auto* decimal = std::get_if<Decimal>(&field)) {
        detail::write_raw(out, static_cast<std::uint8_t>(FieldType::Decimal));
        detail::write_raw(out, decimal->scale);
        detail::write_raw(out, decimal->unscaled);
      } else if (const auto* real = std::get_if<double>(&field)) {
        detail::write_raw(out, static_cast<std::uint8_t>(FieldType::Float));
        detail::write_raw(out, *real);
      } else if (const auto* boolean = std::get_if<bool>(&field)) {
        detail::write_raw(out, static_cast<std::uint8_t>(FieldType::Boolean));
        detail::write_raw(out, static_cast<std::uint8_t>(*boolean ? 1 : 0));
      } else {
        detail::write_raw(out, static_cast<std::uint8_t>(FieldType::Int));
        detail::write_raw(out, std::get<std::int64_t>(field));
      }
    }
  }

  /// \brief Fields of the tuple, in order.
  std::vector<Field> fields_;
  std::uint32_t xmin_{1};
  std::uint32_t xmax_{0};
};

}  // namespace kravidb::storage
