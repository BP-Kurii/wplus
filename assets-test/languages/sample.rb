# Sample: tricky but valid Ruby.
# A comment with brackets ( [ { and a quote " that never closes
require "json"

=begin
Block comment with ( [ { and "quotes"
and the word end inside
=end

module Greeting
  DEFAULT = "Hello (world) [x] {y}".freeze

  def self.build(name, punctuation: "!")
    "#{DEFAULT.split.first}, #{name}#{punctuation}"
  end
end

class Person
  include Comparable
  include Greeting

  attr_reader :name, :age
  attr_accessor :tags

  def initialize(name, age = 0, tags: %w[a b c])
    @name = name
    @age = age
    @tags = tags
  end

  def <=>(other)
    age <=> other.age
  end

  def to_s
    h = { "k" => "value", name: name }
    "#{h["k"]} (#{@name}) #{h[:name]} #{"nested #{age + (1 * 2)}"}"
  end

  def adult?
    age >= 18
  end

  def birthday!
    @age += 1
    self
  end
end

class Counter
  def initialize
    @count = 0
  end

  def tick(step = 1)
    @count += step if step > 0
    @count -= 1 unless @count.positive?
    @count
  end
end

def classify(n)
  if n < 0
    :negative
  elsif n.zero?
    :zero
  else
    :positive
  end
end

def describe(value)
  case value
  when Integer, Float then "number #{value}"
  when /\(\d+\)/ then "parenthesized number"
  when %r{^/usr/(bin|lib)/} then "path"
  when String
    "string"
  else
    "unknown"
  end
end

def risky
  yield
rescue ZeroDivisionError => e
  puts "caught (#{e.message})"
  :failed
rescue StandardError
  :other
else
  :ok
ensure
  puts "cleanup"
end

TEXT = <<~TEXT
  Heredoc with (brackets) [here] and {braces}
  and "quotes" plus 'single' and #{1 + 2} interpolation
TEXT

RAW = <<~'RAW'
  Raw heredoc: #{not interpolated} and ) ] }
RAW

list = %w[alpha beta gamma]
quoted = %q(text (nested) with 'quotes')
double = %Q(value #{list.size} (ok))
symbols = %i[one two three]
pattern = /\(\d+\)/
path = %r{/usr/(bin|lib)/\w+}
sym = :"quoted symbol"
doubler = ->(x) { x * 2 }
adder = lambda do |a, b|
  a + b
end

squares = list.each_with_index.map { |item, i| "#{i}:#{item}" }
list.each do |item|
  puts item
end

i = 0
while i < 3 do
  i += 1
end
until i.zero? do
  i -= 1
end

x = 1 if list.any?
y = (x || 0) / 2
puts "ok" unless y.nil?

person = Person.new("Ann", 17)
puts person.birthday!.adult?, person, classify(3), describe("(12)")
puts risky { 1 / 0 }
puts TEXT, RAW, quoted, double, symbols.inspect, doubler.call(4), adder.(1, 2)
puts squares.inspect, pattern.match?("(1)"), path.source, sym.inspect, Counter.new.tick
puts JSON.generate({ "a" => [1, 2, { "b" => nil }] })
