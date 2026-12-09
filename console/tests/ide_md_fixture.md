# Fixture title

Intro paragraph with `inline code`, **bold with `code` inside**, *italic text*, a
[heading link](#second-heading) and a [bad link](javascript:alert(1)) and ![an image](pic.png).

## Second heading

- item one
- item two with [an anchor](#fixture-title)
  and a continued line
  - nested item
- item three

1. first
2. second
3. third

> quoted line one
> quoted line two
>
> second quoted paragraph

---

| Name | Value |
|---|---|
| `a|b` | 1 |
| plain | 2 |
| three | 3 |

```ember
fn main() {
    cls(1); // <script>alert(1)</script>
}
```

### Third heading

### Third heading

<b>raw html</b> stays text, and so does <script>alert(2)</script>.

#### Fourth heading

```sh
echo "not ember" && ls
```
