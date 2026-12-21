#ifndef EXTRA_ALLOCATOR_FREELIST_H
#define EXTRA_ALLOCATOR_FREELIST_H

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <utility>

namespace extra::allocator {

    struct free_list {
    protected:
        struct chunk_handle {
            
            chunk_handle (std::span<std::byte> span) noexcept : chunk_begin(span.data()) {size() = span.size();}
            
            std::byte* begin () const noexcept {return chunk_begin;}
            std::byte* end   () const noexcept {return chunk_begin + size();}

            std::byte* prepare (std::size_t alignb, std::size_t sizeb) const noexcept {

                constexpr std::size_t overhead {
                    sizeof(info) + sizeof(std::ptrdiff_t)
                };

                std::size_t available {size()};

                if (overhead > available)
                    return nullptr;

                available -= overhead;

                if (sizeb > available)
                    return nullptr;

                void* aligned = begin() + overhead;

                if (std::align(alignb, sizeb, aligned, available) == nullptr)
                    return nullptr;

                std::byte* ptr {static_cast<std::byte*>(aligned)};
                
                const std::ptrdiff_t offset = ptr - begin();
                
                std::memcpy(
                    ptr - sizeof(std::ptrdiff_t),
                    &offset,
                    sizeof(std::ptrdiff_t)
                );
                
                return ptr;
            }
            
            void load  () noexcept {std::memcpy(&chunk_info, chunk_begin, sizeof(info));}
            void store () const noexcept {std::memcpy(chunk_begin, &chunk_info, sizeof(info));}

            bool current_is_use () const noexcept {return chunk_info.state & info::flags::cuse;}
            void current_reset  () noexcept {chunk_info.state&= (~info::flags::cuse);}
            void current_set    () noexcept {chunk_info.state|= info::flags::cuse;}
            
            bool previous_is_use () const noexcept {return chunk_info.state & info::flags::puse;}
            void previous_reset  () noexcept {chunk_info.state&= (~info::flags::puse);}
            void previous_set    () noexcept {chunk_info.state|= info::flags::puse;}
            
            std::size_t& size () noexcept {return chunk_info.size;}
            std::size_t size () const noexcept {return chunk_info.size;}
            
            bool join () noexcept {
                
                const chunk_handle next {chunk_handle::from_chunk_begin(end())};
                
                if (next.current_is_use()) return false;
                
                size()+= next.size();
                
                store();
                return true;
            }
            
            static inline chunk_handle from_ptr (void* ptr) noexcept {
                
                std::ptrdiff_t offset;
                std::memcpy(
                    &offset,
                    static_cast<std::byte*>(ptr) - sizeof(std::ptrdiff_t),
                    sizeof(std::ptrdiff_t)
                );

                return from_chunk_begin(
                    static_cast<std::byte*>(ptr) - offset
                );
            }
            
            static inline chunk_handle from_chunk_begin (std::byte* begin) noexcept {
            
                chunk_handle handle;
                
                handle.chunk_begin = begin;
                handle.load();
                
                return handle;
            }
        
        private:
            chunk_handle () = default;
            
            struct info {
                std::size_t size;
                std::uint8_t state;
                
                struct flags {
                
                    static constexpr std::uint8_t nuse {0};
                    static constexpr std::uint8_t cuse {1 << 0};
                    static constexpr std::uint8_t puse {1 << 1};
                };
            } chunk_info;
            
            std::byte* chunk_begin;
        };
        struct node {

            static inline void include (node* prev, node* next) noexcept {
                
                prev->next->prev = next;
                next->prev = prev;
                
                next->next = prev->next;
                prev->next = next;
            }
            static inline void exclude (node *n) noexcept {
                if (is_loop(n))
                    n->next = n->prev = nullptr;
                else {
                    n->prev->next = n->next;
                    n->next->prev = n->prev;
                }
            }

            static inline void replace (node *node_old, node *node_new) noexcept {
                if (is_loop(node_old)) 
                    loop(node_new);
                else {

                    node_old->prev->next = node_new;
                    node_old->next->prev = node_new;
                    
                    *node_new = *node_old;
                }
            }

            static inline bool is_loop (node *n) noexcept {
                return n->next == n;
            }
            static inline void loop (node *n) noexcept {
                n->prev = n;
                n->next = n;
            }
            
            static inline node* prepare (chunk_handle& handle) noexcept {
                node* nd { 
                    std::launder(
                        reinterpret_cast<node*>(
                            handle.prepare(alignof(node), sizeof(node) + sizeof(node*))
                        )
                    )
                };
                
                if (nd == nullptr) return nullptr;
                
                handle.current_reset();
                handle.previous_set();
                handle.store();
                
                node::set(nd, handle.end());
                
                return nd;
            }
            
            static inline void set (node* newnode, std::byte* chunk_begin) noexcept {
                std::memcpy(
                    chunk_begin - sizeof(node*),
                    &newnode,
                    sizeof(node*)
                );
            }
            static inline node* get (std::byte* chunk_begin) noexcept {
                node* newnode;
                std::memcpy(
                    &newnode,
                    chunk_begin - sizeof(node*),
                    sizeof(node*)
                );
                return newnode;
            }

            node *prev;
            node *next;
        };
    
    public:
        explicit free_list (std::span<std::byte> storage_chunk) noexcept : 
            storage(storage_chunk)
        {
            chunk_handle handle {chunk_handle(storage_chunk)};
            head = node::prepare(handle);
            if (head != nullptr) 
                node::loop(head);
        }
        
        ~free_list () {
            storage = std::span<std::byte>(); 
            head = nullptr;
        }
                                                        
        free_list (const free_list &) = delete;
        free_list& operator= (const free_list &) = delete;
        
        free_list (free_list&& other) noexcept : 
            storage(std::exchange(other.storage, std::span<std::byte>())), 
            head(std::exchange(other.head, nullptr)) {}
        free_list& operator= (free_list&& other) noexcept {
            if (this != &other) {
                storage = std::exchange(other.storage, std::span<std::byte>());
                head = std::exchange(other.head, nullptr);
            }
            return *this;
        }

        template <typename T>
        T* allocate () noexcept { 
            return reinterpret_cast<T*>(
                allocate(1 * sizeof(T), alignof(T))
            );
        }
        template <typename T>
        T* allocate (std::size_t n) noexcept { 
            if (n == 0 || n > std::numeric_limits<std::size_t>::max() / sizeof(T))
                return nullptr;
                
            return reinterpret_cast<T*>(
                allocate(n * sizeof(T), alignof(T))
            ); 
        }

        void deallocate (void* ptr) noexcept {
            if (ptr == nullptr)
                return; 
            
            node *cur_node;
            chunk_handle cur_handle {chunk_handle::from_ptr(ptr)};

            if (cur_handle.begin() != storage.data() && !cur_handle.previous_is_use()) {
                
                cur_handle.current_reset();
                cur_handle.store();
                
                cur_node = node::get(cur_handle.begin());
                
                cur_handle = chunk_handle::from_ptr(cur_node);
                cur_handle.join();
                
                node::set(cur_node, cur_handle.end());
            }
            else {                                                
                cur_node = node::prepare(cur_handle);
                node::loop(cur_node);
            }

            if (cur_handle.end() != storage.data() + storage.size()) {
                
                chunk_handle next_handle {chunk_handle::from_chunk_begin(cur_handle.end())};
                
                if (cur_handle.join()) {
                    
                    node* next {node::get(next_handle.end())};
                    
                    if (node::is_loop(cur_node)) node::replace(next, cur_node);
                    else node::exclude(next);

                    head = cur_node;
                    
                    node::set(cur_node, cur_handle.end());
                }  
                else {
                    
                    next_handle.previous_reset();
                    next_handle.store();
                }                       
            }
            if (node::is_loop(cur_node)) { 
                
                if (head == nullptr) node::loop(cur_node);
                else node::include(head, cur_node);
                    
                head = cur_node;
            }
        }
    protected:
        std::span<std::byte> storage;
        node* head;
        
        void* allocate (std::size_t sizeb, std::size_t alignb) noexcept {
            if (head == nullptr)
                return nullptr;
                
            std::byte* ptr;

            node* cur {head}, *new_cur, copy;

            do {
                copy = *cur;
                
                ptr = allocate_imp(
                    alignb,
                    sizeb,
                    chunk_handle::from_ptr(cur),
                    new_cur
                );
                
                if (ptr != nullptr) {
                    if (new_cur != nullptr) {
                        
                        if (copy.next == cur)
                            node::loop(new_cur);
                        else
                            node::replace(&copy, new_cur);
                        
                        head = new_cur;
                    }
                    else
                        if (copy.next == cur) {
                            head = nullptr;
                        }
                        else {
                            node::exclude(&copy);
                            head = copy.next;
                        }

                    return ptr;
                }
            }
            while ((cur = cur->next) != head);
            
            return nullptr;
        }
        
        std::byte* allocate_imp (
            std::size_t alignb,
            std::size_t sizeb,
            chunk_handle handle,
            node*& nd
        ) noexcept 
        {
            std::byte* ptr;
            
            if (sizeb < sizeof(node) + sizeof(node*)) 
                sizeb = sizeof(node) + sizeof(node*);
            if (alignb < alignof(node))
                alignb = alignof(node);
                
            ptr = handle.prepare(alignb, sizeb);

            if (ptr != nullptr) {
                
                chunk_handle node_handle {
                    std::span<std::byte>(
                        ptr + sizeb, 
                        handle.end() - (ptr + sizeb)
                    )
                };
                
                nd = node::prepare(node_handle);

                if (nd == nullptr) {
                    
                    if (handle.end() != storage.data() + storage.size()) {
                        
                        chunk_handle next_handle {chunk_handle::from_chunk_begin(handle.end())};
                        next_handle.previous_set();
                        next_handle.store();
                    }
                }
                else
                    handle.size()-= node_handle.size();
                
                handle.current_set();
                handle.store();
            }
            else 
                nd = nullptr;
            
            return ptr;
        }
    };
}

#endif /* EXTRA_ALLOCATOR_FREELIST_H */