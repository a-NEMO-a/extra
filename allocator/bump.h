#ifndef EXTRA_ALLOCATOR_BUMP_H
#define EXTRA_ALLOCATOR_BUMP_H

#include <cstddef>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace extra::allocator {
    
    struct bump {
    
        explicit bump (std::span<std::byte> memb) noexcept : 
            storage(memb), cur(memb.data()) {}
        
        ~bump () {
            storage = std::span<std::byte>();
            cur = nullptr;
        }

        template <typename T>
        T* allocate () noexcept { 
            return reinterpret_cast<T*>(allocate(sizeof(T), alignof(T)));
        }

        template <typename T>
        T* allocate (std::size_t n) noexcept { 
            if (n == 0 || n > std::numeric_limits<std::size_t>::max() / sizeof(T))
                return nullptr;

            return reinterpret_cast<T*>(allocate(n * sizeof(T), alignof(T)));
        }

        void deallocate () noexcept {
            cur = storage.data();
        }
                        
        bump (const bump&) = delete;
        bump& operator= (const bump&) = delete;
        
        bump (bump&& other) noexcept : 
            storage(std::exchange(other.storage, std::span<std::byte>())), 
            cur(std::exchange(other.cur, nullptr)) {}

        bump& operator= (bump&& other) noexcept {
            if (this != &other) {
                storage = std::exchange(other.storage, std::span<std::byte>());
                cur = std::exchange(other.cur, nullptr);
            }
            return *this;
        }
        
    protected:
        std::span<std::byte> storage;
        std::byte* cur;
        
        void* allocate (std::size_t sizeb, std::size_t alignb) noexcept {
            if (sizeb == 0)
                return nullptr;

            std::size_t space {
                storage.size() - static_cast<std::size_t>(cur - storage.data())
            };

            void* aligned_cur {cur};
            void* ptr {std::align(alignb, sizeb, aligned_cur, space)};

            if (ptr != nullptr)
                cur = static_cast<std::byte*>(aligned_cur) + sizeb;
            
            return ptr;  
        }
    };
}

#endif /* EXTRA_ALLOCATOR_BUMP_H */
