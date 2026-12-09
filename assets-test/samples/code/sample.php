<?php
declare(strict_types=1);

namespace App;

/**
 * Sample PHP file for w+.
 */
final class Greeter
{
    private const PREFIX = 'Hallo';

    public function __construct(private string $name = "Welt") {}

    public function greet(): string
    {
        $items = ['a' => 1, 'b' => 2.5, 'c' => null, 'd' => true];
        foreach ($items as $key => $value) {
            echo "{$key}: " . var_export($value, true) . PHP_EOL;
        }
        return sprintf('%s, %s!', self::PREFIX, $this->name); // Kommentar
    }
}

echo (new Greeter('Köln'))->greet();
?>
<p>HTML nach PHP: <?= htmlspecialchars("<b>") ?></p>
