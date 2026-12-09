// Sample: tricky but valid Objective-C.
// A comment with brackets ( [ { and a quote " that never closes
/* block comment with ) ] } and 'quotes' */
#import <Foundation/Foundation.h>
#import "Helper.h"

#define SQUARE(x) ((x) * (x))
#define MAX_OF(a, b) ((a) > (b) ? (a) : (b))
#define LOG(fmt, ...) NSLog(@"[%s] " fmt, __func__, ##__VA_ARGS__)

typedef void (^Callback)(NSString *name, NSInteger count);
typedef NS_ENUM(NSInteger, Mode) {
    ModeOff = 0,
    ModeOn,
};

static NSString *const kTitle = @"Title with ( paren and \"quote\"";
static const char *kCString = "C string with { and ( and \" quote";
static const char kBrace = '{';
static const char kQuote = '\'';

@protocol Greeter <NSObject>
- (NSString *)greet:(NSString *)name;
@optional
- (void)reset;
@end

@interface Person : NSObject <Greeter>
@property (nonatomic, copy) NSString *name;
@property (nonatomic, assign) NSInteger age;
@property (nonatomic, strong) NSMutableArray<NSString *> *tags;
- (instancetype)initWithName:(NSString *)name age:(NSInteger)age;
- (void)doSomething:(NSString *)x with:(id)y;
+ (instancetype)personNamed:(NSString *)name;
@end

@interface Person ()
@property (nonatomic, copy) Callback callback;
@end

@implementation Person

- (instancetype)initWithName:(NSString *)name age:(NSInteger)age {
    self = [super init];
    if (self) {
        _name = [name copy];
        _age = age;
        _tags = [NSMutableArray array];
    }
    return self;
}

+ (instancetype)personNamed:(NSString *)name {
    return [[self alloc] initWithName:name age:0];
}

- (NSString *)greet:(NSString *)name {
    return [NSString stringWithFormat:@"Hello %@, I am %@ (%ld)", name, self.name, (long)self.age];
}

- (void)doSomething:(NSString *)x with:(id)y {
    NSLog(@"%@ %@", x, y);
}

- (void)runWith:(Callback)cb {
    self.callback = cb;
    __block NSInteger total = 0;
    void (^adder)(NSInteger) = ^(NSInteger n) {
        total += SQUARE(n + 1);
    };
    for (NSInteger i = 0; i < 3; i++) {
        adder(i);
    }
    dispatch_async(dispatch_get_main_queue(), ^{
        self.callback(@"done", total);
    });
}

@end

int main(int argc, const char *argv[]) {
    @autoreleasepool {
        Person *p = [Person personNamed:@"Ann"];
        NSArray *list = @[ @"a", @"b (c)", @1, @(2 + 3), @YES ];
        NSDictionary *dict = @{
            @"name": p.name,
            @"list": list,
            @"nested": @{ @"k": @"v}" },
        };
        [p doSomething:@"x" with:[list objectAtIndex:0]];
        [p doSomething:@"y" with:[dict objectForKey:@"name"]];
        NSString *msg = [p greet:[[NSString alloc] initWithFormat:@"%d", MAX_OF(1, 2)]];
        NSLog(@"%@ %@ %s %c %c", msg, kTitle, kCString, kBrace, kQuote);
        @try {
            [p runWith:^(NSString *name, NSInteger count) {
                NSLog(@"%@: %ld", name, (long)count);
            }];
        } @catch (NSException *e) {
            NSLog(@"caught %@", e.reason);
        } @finally {
            NSLog(@"finally");
        }
        switch (p.age) {
            case 0: {
                LOG(@"zero");
                break;
            }
            default:
                break;
        }
    }
    return 0;
}
