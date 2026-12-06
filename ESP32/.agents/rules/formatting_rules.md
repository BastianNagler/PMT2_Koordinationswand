---
trigger: always_on
---

# Code Formatting Rules

## 1. Brace Style (Allman)
- Place opening `{` on its own new line for classes, structs, enums, namespaces, functions, methods, `if` / `else if` / `else`, `for`, `while`, and `switch`.
- Place `else` and `else if` on a new line after the closing `}`.
- Always enclose control-flow bodies in braces `{ ... }` (never write braceless single-line `if`, `for`, or `while` statements).

## 2. Indentation & Alignment
- **Spaces Only:** Indent with 4 spaces per level; never use tabs.
- **Class Access Specifiers:** Align `public:`, `protected:`, and `private:` flush with the enclosing `class` / `struct` (0 extra indent); indent members by 4 spaces.
- **`switch` / `case` Labels:** Align `case` and `default` labels flush with `switch` (0 extra indent); indent statements inside each case by 4 spaces.

## 3. Pointers, References & Spacing
- **Right-Aligned `*` / `&`:** Attach `*` and `&` to the identifier (`LedDriver &leds`, `const char *const ptr`, `const GameSettings &settings`), not to the type.
- **Single-Space Operators:** Use a single space around binary operators and `=` (do not column-align consecutive declarations or assignments with extra padding).
- **Line Wrapping:** Align wrapped parameter lists and multi-line conditions cleanly with the opening parenthesis or expression.

## 4. Reference Example
```cpp
class Example
{
private:
    const char *const label;

public:
    void handle(const SensorState &state, const uint8_t mode)
    {
        switch (mode)
        {
        case 0:
            if (!state.isPressed(0))
            {
                return;
            }
            break;
        default:
            break;
        }
    }
};
```
