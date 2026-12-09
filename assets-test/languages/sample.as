// Sample: tricky but valid ActionScript 3.
// A comment with brackets ( [ { and a quote " that never closes
/* block comment with ) ] } and 'quotes' */
package com.example.demo
{
    import flash.display.Sprite;
    import flash.events.Event;
    import flash.events.MouseEvent;
    import flash.utils.Dictionary;

    public interface IGreeter
    {
        function greet(name:String):String;
    }

    public class Demo extends Sprite implements IGreeter
    {
        public static const VERSION:String = "1.0 (beta)";
        private static const PATTERN:RegExp = /\d+/g;
        private static const BRACKETS:RegExp = /[\[\](){}]+/;

        private var _count:int = 0;
        private var _items:Vector.<int> = new Vector.<int>();
        private var _names:Array = ["a", "b [c]", 'it\'s'];
        private var _lookup:Dictionary = new Dictionary();

        public function Demo()
        {
            super();
            addEventListener(Event.ADDED_TO_STAGE, onAdded);
        }

        private function onAdded(event:Event):void
        {
            removeEventListener(Event.ADDED_TO_STAGE, onAdded);
            stage.addEventListener(MouseEvent.CLICK, function(e:MouseEvent):void
            {
                _count++;
                trace("clicked (" + _count + ") at {" + e.stageX + "}");
            });
            _items.push(1, 2, 3);
            var half:Number = (_count + 1) / 2 / 3;
            trace(half, "text with /* not a comment */ inside");
        }

        public function get count():int
        {
            return _count;
        }

        public function set count(value:int):void
        {
            if (value < 0)
            {
                throw new ArgumentError("negative value (" + value + ")");
            }
            _count = value;
        }

        public function greet(name:String):String
        {
            return "Hello, " + name + "! [" + VERSION + "]";
        }

        public function extract(text:String):Array
        {
            var result:Array = [];
            var match:Object = PATTERN.exec(text);
            while (match != null)
            {
                result.push(int(match[0]));
                match = PATTERN.exec(text);
            }
            return result;
        }

        public function sum(...values):Number
        {
            var total:Number = 0;
            for each (var v:Number in values)
            {
                total += v;
            }
            return total;
        }

        public function classify(n:int):String
        {
            switch (n)
            {
                case 0:
                    return "zero";
                case 1:
                case 2:
                    return "small";
                default:
                    return n > 100 ? "huge" : "large";
            }
        }

        public function process():void
        {
            try
            {
                var obj:Object = {name: "x", list: [1, 2, {deep: "}"}]};
                for (var key:String in obj)
                {
                    _lookup[key] = obj[key];
                }
                if (_names.length > 2 && _items.length == 3)
                {
                    trace(classify(_items[0]), sum(1, 2, 3));
                }
                else if (_count == 0)
                {
                    trace("empty");
                }
            }
            catch (e:Error)
            {
                trace("error: " + e.message);
            }
            finally
            {
                _count = 0;
            }
        }
    }
}
