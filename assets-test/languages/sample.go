// Package main is a sample with tricky but valid constructs.
// A comment with brackets ( [ { and a quote ' that never closes.
package main

import (
	"fmt"
	"sort"
	"strings"
	"sync"
	"time"
)

/* block comment with ) ] } and "quotes" */

const rawText = `raw string with { ( [ and "quotes" and 'single'
and a second line with \n staying literal`

const pattern = `^\(\d+\)[{}]$`

type Point struct {
	X, Y int `json:"x,omitempty" xml:"pos"`
	Name string `json:"name"`
}

type Shape interface {
	Area() float64
	Perimeter() float64
}

type Rect struct{ W, H float64 }

func (r Rect) Area() float64      { return r.W * r.H }
func (r Rect) Perimeter() float64 { return 2 * (r.W + r.H) }

type Stack[T any] struct {
	items []T
}

func (s *Stack[T]) Push(v T) { s.items = append(s.items, v) }

func (s *Stack[T]) Pop() (T, bool) {
	var zero T
	if len(s.items) == 0 {
		return zero, false
	}
	v := s.items[len(s.items)-1]
	s.items = s.items[:len(s.items)-1]
	return v, true
}

func counter() func() int {
	n := 0
	return func() int {
		n++
		return n
	}
}

func runes(s string) int {
	open := '{'
	quote := '\''
	dq := '"'
	count := 0
	for _, r := range s {
		if r == open || r == quote || r == dq || r == '(' {
			count++
		}
	}
	return count
}

func worker(id int, jobs <-chan int, results chan<- string, wg *sync.WaitGroup) {
	defer wg.Done()
	for j := range jobs {
		results <- fmt.Sprintf("worker %d: job %d (%s)", id, j, strings.Repeat("*", j))
	}
}

func main() {
	points := []Point{
		{X: 1, Y: 2, Name: "a"},
		{
			X:    3,
			Y:    4,
			Name: "b{",
		},
	}
	byName := map[string][]int{
		"one": {1},
		"two": {1, 2},
	}
	sort.Slice(points, func(i, j int) bool {
		return points[i].X > points[j].X
	})

	jobs := make(chan int, 5)
	results := make(chan string, 5)
	var wg sync.WaitGroup
	for w := 1; w <= 2; w++ {
		wg.Add(1)
		go worker(w, jobs, results, &wg)
	}
	for i := 1; i <= 3; i++ {
		jobs <- i
	}
	close(jobs)
	go func() {
		wg.Wait()
		close(results)
	}()

	timeout := time.After(50 * time.Millisecond)
loop:
	for {
		select {
		case r, ok := <-results:
			if !ok {
				break loop
			}
			fmt.Println(r)
		case <-timeout:
			fmt.Println("timeout")
			break loop
		}
	}

	var shape Shape = Rect{W: 2, H: 3}
	switch v := shape.(type) {
	case Rect:
		fmt.Println("rect", v.Area())
	default:
		fmt.Println("other")
	}
	next := counter()
	st := &Stack[int]{}
	st.Push(next())
	fmt.Println(rawText, pattern, runes("{('\""), points, byName, shape.Perimeter())
}
