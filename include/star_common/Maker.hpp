#pragma once

#include <concepts>
#include <cstddef>
#include <exception>
#include <expected>
#include <memory>
#include <stdexcept>
#include <string>

namespace star::common
{
/// @brief Requirements for the type produced by a Maker: values are built in place with placement new
/// over pre-filled storage, so they must be default-constructible (pre-fillable) and destructible
/// (safe for the owner to destroy however far make() got).
template <typename T>
concept Makeable = std::default_initializable<T> && std::destructible<T>;

/// @brief Hook contract a Maker subclass must satisfy: produce() builds one value of T reporting failure
/// as E, and mapException() classifies an escaped exception into E. Both must be public — the hooks are
/// called through a MakerImpl-checked reference, and a concept cannot observe protected members.
/// Configuration pre-checks belong at the top of produce(); a failure there is reported before any later
/// slot is written.
template <typename M, typename T, typename E>
concept MakerImpl = Makeable<T> && requires(M &maker, std::exception_ptr exception) {
    { maker.produce() } -> std::same_as<std::expected<T, E>>;
    { maker.mapException(std::move(exception)) } -> std::same_as<E>;
};

/// @brief Base for objects that build one or more values of type T.
///
/// make() is implemented once here, on top of the shared buildAll() skeleton. A concrete maker derives
/// from Maker<Self, T, E> (CRTP) and provides the two public hooks the MakerImpl concept requires:
/// produce() and mapException().
///
/// @tparam M The concrete maker type (CRTP).
/// @tparam T The type produced by the maker. Must satisfy Makeable.
/// @tparam E The error type reported when building fails.
template <typename M, Makeable T, typename E> class Maker
{
  public:
    virtual ~Maker() = default;

    /// @brief Build num values of type T in place at dst via placement new, discarding whatever dst held
    /// before — pass pre-filled storage (e.g. std::vector<T>(num)) so every slot always holds a destroyable
    /// value. On failure make() destroys its own prefix, leaving no caller-created values behind.
    ///
    /// @param dst Pointer to storage for num values of type T.
    /// @param num Number of values to build.
    /// @return The number of values built, or the error that occurred.
    [[nodiscard]] virtual std::expected<size_t, E> make(T *dst, size_t num) noexcept
    {
        return buildAll(dst, num);
    }

    /// @brief Build a single value and return it, throwing if make() reports an error.
    /// Convenience for lazy single-value callers such as object pools.
    [[nodiscard]] T operator()()
    {
        T value;
        const auto result = make(&value, 1);
        if (!result)
        {
            ThrowMakeError(result.error());
        }

        return value;
    }

  protected:
    /// @brief Build num values in place at dst by calling produce() per slot, owning cleanup on every
    /// failure: the built prefix is destroyed via destroyBuilt and the error (or mapException-mapped
    /// exception) is returned. Never throws. Operates on the concrete maker (CRTP Self).
    std::expected<size_t, E> buildAll(T *dst, size_t num)
    {
        // The concrete maker must provide the hooks. Asserted here — inside a member function body —
        // rather than in the class template's parameter constraints, because at base-class instantiation
        // time M is still incomplete and its hooks cannot be inspected yet.
        static_assert(MakerImpl<M, T, E>, "A Maker subclass must provide public produce() and mapException() hooks");

        M &maker = static_cast<M &>(*this);
        size_t created = 0;

        try
        {
            for (; created < num; ++created)
            {
                std::expected<T, E> value = maker.produce();
                if (!value)
                {
                    destroyBuilt(dst, created);
                    return std::unexpected(std::move(value.error()));
                }

                std::construct_at(dst + created, std::move(*value));
            }
        }
        catch (...)
        {
            destroyBuilt(dst, created);
            return std::unexpected(maker.mapException(std::current_exception()));
        }

        return created;
    }

  private:
    /// @brief Destroy a partially built prefix of Maker destination storage, restoring each destroyed
    /// slot to a default-constructed value so the owner's normal cleanup stays well defined.
    static void destroyBuilt(T *dst, size_t built) noexcept
    {
        for (size_t i = 0; i < built; ++i)
        {
            try
            {
                std::destroy_at(dst + i);
            }
            catch (...)
            {
                // Keep destroying the remaining slots; nothing may escape this noexcept error path.
            }

            // Restore the Makeable invariant: every slot holds a destroyable value.
            std::construct_at(dst + i);
        }
    }

    [[noreturn]] static void ThrowMakeError(const E &error)
    {
        if constexpr (requires { std::string(error.detail); })
        {
            throw std::runtime_error(error.detail);
        }
        else
        {
            throw std::runtime_error("Maker failed to build a value");
        }
    }
};
} // namespace star::common
